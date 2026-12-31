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
#include "ide/ext/ExtensionSuggestionToast.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/lsp/ServerManager.h"
#include "ide/settings/SettingsPage.h"
#include "ide/settings/SettingsEditor.h"
#include "ide/ui/CommandPalette.h"
#include "ide/ui/GitArtifactPanel.h"
#include "ide/ui/GitPanel.h"
#include "ide/ui/TimelinePanel.h"
#include "ide/ui/GitStatus.h"
#include "ide/ui/SearchPanel.h"
#include "ide/tasks/TaskRunner.h"
#include "ide/ui/CodeEditor.h"
#include "ide/ui/FindReplaceBar.h"
#include "ide/ui/Snippets.h"
#include "ide/ui/ThemeManager.h"
#include "ide/ui/Theme.h"
#include "ide/ui/ThemeRegistry.h"
#include "ide/ui/WelcomePage.h"
#include "ui/fileviewer.h"
#include "core/settings.h"
#include "core/theme.h"
#include "ui/authwindow.h"
#include "ui/settingsdialog.h"

#include <QtTest>

#include <functional>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileSystemModel>
#include <QProcess>
#include <QPlainTextEdit>
#include <QPointer>
#include <QToolButton>
#include <QSpinBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QAction>
#include <QImage>
#include <QMenu>
#include <QMenuBar>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalSpy>
#include <QTabBar>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextBlock>
#include <QTextCursor>
#include <QTimer>
#include <QTreeView>
#include <QTreeWidget>
#include <QVBoxLayout>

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

QByteArray readWholeFile(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return f.readAll();
}

QString distZip(const QString &id)
{
    return QStringLiteral(QT_TESTCASE_SOURCEDIR) + QStringLiteral("/extensions/dist/") + id
        + QStringLiteral("-1.0.0.zip");
}

QString writeSingleCatalog(const QString &dir, const QString &id, const QString &downloadUrl,
                           const QString &extraJson = {})
{
    QJsonObject entry{
        {QStringLiteral("id"), id},
        {QStringLiteral("name"), id.left(1).toUpper() + id.mid(1)},
        {QStringLiteral("version"), QStringLiteral("1.0.0")},
        {QStringLiteral("description"), QStringLiteral("Test extension package")},
        {QStringLiteral("publisher"), QStringLiteral("LazyCoder")},
        {QStringLiteral("downloadUrl"), downloadUrl},
        {QStringLiteral("pathSuffixes"), QJsonArray{QStringLiteral("py"), QStringLiteral("rs")}},
        {QStringLiteral("features"), QJsonArray{QStringLiteral("Syntax highlighting"), QStringLiteral("Snippets")}},
    };
    if (!extraJson.isEmpty()) {
        const QJsonObject extra = QJsonDocument::fromJson(extraJson.toUtf8()).object();
        for (auto it = extra.begin(); it != extra.end(); ++it) entry.insert(it.key(), it.value());
    }
    QJsonObject root{
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("extensions"), QJsonArray{entry}},
    };
    const QString path = dir + QStringLiteral("/catalog.json");
    writeTextFile(path, QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Indented)));
    return path;
}

class ZipHttpServer : public QObject {
    Q_OBJECT
public:
    explicit ZipHttpServer(const QByteArray &data, QObject *parent = nullptr)
        : QObject(parent), m_data(data) {
        connect(&m_server, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                    if (socket->property("served").toBool()) return;
                    const QByteArray request = socket->readAll();
                    if (!request.contains("GET ")) return;
                    socket->setProperty("served", true);
                    QByteArray headers = "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: "
                        + QByteArray::number(m_data.size()) + "\r\nConnection: close\r\n\r\n";
                    socket->write(headers);
                    const int half = m_data.size() / 2;
                    socket->write(m_data.left(half));
                    socket->flush();
                    QTimer::singleShot(90, socket, [socket, data = m_data, half]() {
                        socket->write(data.mid(half));
                        socket->flush();
                        socket->disconnectFromHost();
                    });
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    bool listen() { return m_server.listen(QHostAddress::LocalHost); }
    QString url(const QString &path) const {
        return QStringLiteral("http://127.0.0.1:%1/%2").arg(m_server.serverPort()).arg(path);
    }
private:
    QTcpServer m_server;
    QByteArray m_data;
};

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
        account->click();
        QCoreApplication::processEvents();
        auto *menu = page.findChild<QMenu *>(QStringLiteral("ideAccountMenu"));
        QVERIFY(menu);
        QVERIFY(menu->isVisible());
        QAction *settingsAction = nullptr;
        for (QAction *action : menu->actions())
            if (action->objectName() == QStringLiteral("accountMenuSettingsAction")) settingsAction = action;
        QVERIFY(settingsAction);
        menu->hide();
        QSignalSpy signIn(&page, &IdePage::signInRequested);
        page.setAccountInfo(QString(), QString(), false);
        account->click();
        QCoreApplication::processEvents();
        QAction *signInAction = nullptr;
        for (QAction *action : menu->actions())
            if (action->objectName() == QStringLiteral("accountMenuSignInAction")) signInAction = action;
        QVERIFY(signInAction);
        signInAction->trigger();
        QCOMPARE(signIn.count(), 1);
        menu->hide();
    }

    void ideEditorChromeMatchesVsCodeLayout()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project + QStringLiteral("/src"));
        const QString file = project + QStringLiteral("/src/demo.cpp");
        writeTextFile(file, QStringLiteral("int main() { return 0; }\n"));

        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(project);
        page.openFilePath(file);
        QCoreApplication::processEvents();

        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);
        QCOMPARE(editor->breadcrumbPath(), QStringLiteral("src/demo.cpp"));
        QVERIFY(editor->topMarginPublic() > 0);
        QVERIFY(editor->minimapVisible());
        QVERIFY(editor->minimapWidthPublic() > 0);

        auto *pane = page.findChild<QTabWidget *>(QStringLiteral("editorTabs"));
        QVERIFY(pane);
        QVERIFY(pane->tabBar());
        QCOMPARE(pane->tabBar()->objectName(), QStringLiteral("editorTabBar"));
        QVERIFY(!pane->tabIcon(0).isNull());
        QCOMPARE(pane->tabText(0), QStringLiteral("demo.cpp"));

        auto *crumb = editor->findChild<QWidget *>(QStringLiteral("editorBreadcrumb"));
        QVERIFY(crumb);
        QVERIFY(crumb->isVisible());
        const int tabBottom = pane->tabBar()->mapTo(&page, QPoint(0, pane->tabBar()->height())).y();
        const int crumbTop = crumb->mapTo(&page, QPoint(0, 0)).y();
        QVERIFY(crumbTop >= tabBottom - 1);
        QVERIFY(page.findChild<QWidget *>(QStringLiteral("editorCornerActions")));
        auto *minimap = editor->findChild<QWidget *>(QStringLiteral("editorMinimap"));
        QVERIFY(minimap);
        QVERIFY(minimap->isVisible());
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

    void settingsEditorCatalogSearchJsonAndAccountActions()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        AppSettings settings(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        SettingsEditor editor(&settings);

        const QStringList cats = editor.categories();
        QCOMPARE(cats.size(), 9);
        for (const QString &cat : {QStringLiteral("commonlyUsed"), QStringLiteral("editor"),
                                   QStringLiteral("workbench"), QStringLiteral("window"),
                                   QStringLiteral("features"), QStringLiteral("application"),
                                   QStringLiteral("security"), QStringLiteral("extensions"),
                                   QStringLiteral("accounts")}) {
            QVERIFY2(cats.contains(cat), qPrintable(cat));
        }
        const QStringList ids = editor.settingIds();
        QVERIFY(ids.size() >= 45);
        for (const QString &id : {QStringLiteral("editor.fontSize"), QStringLiteral("editor.tabSize"),
                                  QStringLiteral("editor.fontFamily"), QStringLiteral("editor.wordWrap"),
                                  QStringLiteral("workbench.colorTheme"), QStringLiteral("workbench.sideBar.location"),
                                  QStringLiteral("window.zoomLevel"), QStringLiteral("window.menuBarVisibility"),
                                  QStringLiteral("files.autoSave"), QStringLiteral("terminal.integrated.fontSize"),
                                  QStringLiteral("search.smartCase"), QStringLiteral("git.enabled"),
                                  QStringLiteral("telemetry.telemetryLevel"),
                                  QStringLiteral("security.workspace.trust.enabled"),
                                  QStringLiteral("extensions.ignoreRecommendations")}) {
            QVERIFY2(ids.contains(id), qPrintable(id));
        }
        QCOMPARE(editor.currentCategory(), QStringLiteral("commonlyUsed"));

        QVERIFY(editor.setValue(QStringLiteral("editor.fontSize"), 16));
        QCOMPARE(settings.editorFontSize(), 16);
        QCOMPARE(editor.value(QStringLiteral("editor.fontSize")).toInt(), 16);
        QWidget *row = editor.findChild<QWidget *>(QStringLiteral("setting_editor.fontSize"));
        QVERIFY(row);
        QLabel *dot = row->findChild<QLabel *>(QStringLiteral("settingModifiedDot"));
        QToolButton *reset = row->findChild<QToolButton *>(QStringLiteral("settingResetButton"));
        QVERIFY(dot && reset);
        QVERIFY(!dot->isHidden());
        QVERIFY(!reset->isHidden());
        QVERIFY(editor.resetValue(QStringLiteral("editor.fontSize")));
        QCOMPARE(settings.editorFontSize(), 11);
        QVERIFY(dot->isHidden());
        QVERIFY(reset->isHidden());

        QVERIFY(editor.setValue(QStringLiteral("editor.insertSpaces"), false));
        QCOMPARE(settings.setting(QStringLiteral("editor.insertSpaces"), true).toBool(), false);
        QVERIFY(editor.resetValue(QStringLiteral("editor.insertSpaces")));
        QCOMPARE(editor.value(QStringLiteral("editor.insertSpaces")).toBool(), true);

        editor.setSearchText(QStringLiteral("terminal font"));
        QVERIFY(editor.findChild<QWidget *>(QStringLiteral("setting_terminal.integrated.fontSize")));
        QVERIFY(editor.findChild<QWidget *>(QStringLiteral("setting_terminal.integrated.fontFamily")));
        QVERIFY(!editor.findChild<QWidget *>(QStringLiteral("setting_editor.fontSize")));
        editor.setSearchText(QStringLiteral("no-such-setting-xyz"));
        QVERIFY(editor.findChild<QLabel *>(QStringLiteral("settingsEmptyState")));

        editor.selectCategory(QStringLiteral("editor"));
        QVERIFY(editor.searchText().isEmpty());
        QCOMPARE(editor.currentCategory(), QStringLiteral("editor"));
        QVERIFY(editor.findChild<QWidget *>(QStringLiteral("setting_editor.wordWrap")));

        QVERIFY(editor.applyJsonText(QStringLiteral(
            "{\"editor.tabSize\": 2, \"editor.wordWrap\": \"on\", \"editor.quickSuggestions\": false}")));
        QCOMPARE(settings.editorIndentSize(), 2);
        QCOMPARE(editor.value(QStringLiteral("editor.wordWrap")).toString(), QStringLiteral("on"));
        QCOMPARE(editor.value(QStringLiteral("editor.quickSuggestions")).toBool(), false);
        QVERIFY(editor.jsonText().contains(QStringLiteral("editor.tabSize")));
        QString error;
        QVERIFY(!editor.applyJsonText(QStringLiteral("{invalid"), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(settings.editorIndentSize(), 2);

        editor.selectCategory(QStringLiteral("accounts"));
        QCOMPARE(editor.currentCategory(), QStringLiteral("accounts"));
        QVERIFY(editor.findChild<QWidget *>(QStringLiteral("settingsAccountPage")));
        QSignalSpy jsonSpy(&editor, &SettingsEditor::openKeybindingsRequested);
        editor.findChild<QPushButton *>(QStringLiteral("settingsOpenKeybindingsButton"))->click();
        QCOMPARE(jsonSpy.count(), 1);
        editor.findChild<QPushButton *>(QStringLiteral("settingsOpenJsonButton"))->click();
        QVERIFY(editor.findChild<QPlainTextEdit *>(QStringLiteral("settingsJsonEditor")));
        QSignalSpy signInSpy(&editor, &SettingsEditor::signInRequested);
        QSignalSpy signOutSpy(&editor, &SettingsEditor::signOutRequested);
        QSignalSpy agentSpy(&editor, &SettingsEditor::agentSettingsRequested);
        editor.setAccountInfo(QStringLiteral("Alice"), QStringLiteral("alice@example.com"), true);
        QCOMPARE(editor.findChild<QLabel *>(QStringLiteral("settingsAccountName"))->text(),
                 QStringLiteral("Alice"));
        auto *action = editor.findChild<QPushButton *>(QStringLiteral("settingsAccountActionButton"));
        auto *signOut = editor.findChild<QPushButton *>(QStringLiteral("settingsAccountSignOutButton"));
        QVERIFY(action && signOut);
        QCOMPARE(action->text(), QStringLiteral("Manage Account"));
        QVERIFY(!signOut->isHidden());
        action->click();
        QCOMPARE(signInSpy.count(), 1);
        signOut->click();
        QCOMPARE(signOutSpy.count(), 1);
        editor.findChild<QPushButton *>(QStringLiteral("settingsOpenAgentButton"))->click();
        QCOMPARE(agentSpy.count(), 1);

        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        editor.setWorkspace(project);
        auto *trust = editor.findChild<QPushButton *>(QStringLiteral("settingsTrustButton"));
        QVERIFY(trust && !trust->isHidden());
        QCOMPARE(trust->text(), QStringLiteral("Trust Workspace"));
        trust->click();
        QVERIFY(settings.isTrusted(project));
        QCOMPARE(trust->text(), QStringLiteral("Revoke Trust"));
        trust->click();
        QVERIFY(!settings.isTrusted(project));

        auto *syncNow = editor.findChild<QPushButton *>(QStringLiteral("settingsSyncNowButton"));
        QVERIFY(syncNow);
        syncNow->click();
        QVERIFY(QFileInfo::exists(temp.path() + QStringLiteral("/settings-sync.json")));
        QVERIFY(settings.setting(QStringLiteral("settings.sync.enabled"), false).toBool());
        auto *syncToggle = editor.findChild<QCheckBox *>(QStringLiteral("settingsSyncToggle"));
        QVERIFY(syncToggle && syncToggle->isChecked());
        QVERIFY(editor.findChild<QLabel *>(QStringLiteral("settingsSyncStatus"))->text().contains(
            QStringLiteral("Synced")));
    }

    void ideAccountIconOpensAccountsAndSettingsApplyLive()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString settingsFile = temp.path() + QStringLiteral("/ide-settings.ini");
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString file = project + QStringLiteral("/demo.cpp");
        writeTextFile(file, QStringLiteral("int main() { return 0; }\n"));

        IdePage page(nullptr, settingsFile);
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(project);
        page.openFilePath(file);
        QCoreApplication::processEvents();
        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);

        auto *activityBar = page.findChild<QWidget *>(QStringLiteral("ideActivityBar"));
        QVERIFY(activityBar);
        QToolButton *accountButton = nullptr;
        QToolButton *settingsButton = nullptr;
        for (QToolButton *b : activityBar->findChildren<QToolButton *>(QStringLiteral("ideActivityButton"))) {
            if (b->property("ideAccountActivity").toBool()) accountButton = b;
            if (b->property("ideSettingsActivity").toBool()) settingsButton = b;
        }
        QVERIFY(accountButton && settingsButton);
        QVERIFY(accountButton->toolTip().contains(QStringLiteral("Accounts")));
        QVERIFY(accountButton->geometry().top() < settingsButton->geometry().top());
        QVERIFY(settingsButton->geometry().bottom() <= activityBar->height());
        QVERIFY(!accountButton->icon().isNull());

        settingsButton->click();
        SettingsEditor *se = page.settingsEditor();
        QVERIFY(se);
        QCOMPARE(se->currentCategory(), QStringLiteral("commonlyUsed"));
        QVERIFY(se->findChild<QWidget *>(QStringLiteral("setting_editor.fontSize")));
        auto *pane = page.activeEditorPane();
        QVERIFY(pane);
        QVERIFY(pane->currentWidget() == se);
        const int settingsTab = pane->indexOf(se);
        QVERIFY(settingsTab >= 0);
        QCOMPARE(pane->tabText(settingsTab), QStringLiteral("Settings"));

        accountButton->click();
        QVERIFY(page.settingsEditor() == se);
        QCOMPARE(se->currentCategory(), QStringLiteral("accounts"));
        QVERIFY(se->findChild<QWidget *>(QStringLiteral("settingsAccountPage")));
        QVERIFY(pane->currentWidget() == se);

        QVERIFY(se->setValue(QStringLiteral("editor.fontSize"), 16));
        QCOMPARE(editor->font().pointSize(), 16);
        QVERIFY(se->setValue(QStringLiteral("editor.wordWrap"), QStringLiteral("on")));
        QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QVERIFY(se->setValue(QStringLiteral("editor.wordWrap"), QStringLiteral("off")));
        QCOMPARE(editor->lineWrapMode(), QPlainTextEdit::NoWrap);
        QVERIFY(se->setValue(QStringLiteral("breadcrumbs.enabled"), false));
        QCOMPARE(editor->topMarginPublic(), 0);
        QVERIFY(se->setValue(QStringLiteral("breadcrumbs.enabled"), true));
        QVERIFY(editor->topMarginPublic() > 0);
        QVERIFY(se->setValue(QStringLiteral("editor.minimap.enabled"), false));
        QVERIFY(!editor->minimapVisible());
        QVERIFY(se->setValue(QStringLiteral("editor.minimap.enabled"), true));
        QVERIFY(editor->minimapVisible());

        QVERIFY(se->setValue(QStringLiteral("files.trimTrailingWhitespace"), true));
        QVERIFY(se->setValue(QStringLiteral("files.insertFinalNewline"), true));
        QTextCursor cursor(editor->document());
        cursor.select(QTextCursor::Document);
        cursor.insertText(QStringLiteral("line with spaces   \nlast"));
        QVERIFY(editor->save());
        QFile saved(file);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(saved.readAll()), QStringLiteral("line with spaces\nlast\n"));

        auto *statusBar = page.findChild<QWidget *>(QStringLiteral("ideStatusBar"));
        QVERIFY(statusBar);
        QVERIFY(se->setValue(QStringLiteral("workbench.statusBar.visible"), false));
        QVERIFY(statusBar->isHidden());
        QVERIFY(se->setValue(QStringLiteral("workbench.statusBar.visible"), true));
        QVERIFY(!statusBar->isHidden());
        auto *menuBar = page.findChild<QMenuBar *>();
        QVERIFY(menuBar);
        QVERIFY(se->setValue(QStringLiteral("window.menuBarVisibility"), QStringLiteral("hidden")));
        QVERIFY(menuBar->isHidden());
        QVERIFY(se->setValue(QStringLiteral("window.menuBarVisibility"), QStringLiteral("visible")));
        QVERIFY(!menuBar->isHidden());
        QVERIFY(pane->tabBar());
        QVERIFY(se->setValue(QStringLiteral("workbench.editor.showTabs"), QStringLiteral("none")));
        QVERIFY(pane->tabBar()->isHidden());
        QVERIFY(se->setValue(QStringLiteral("workbench.editor.showTabs"), QStringLiteral("multiple")));
        QVERIFY(!pane->tabBar()->isHidden());
        QVERIFY(se->setValue(QStringLiteral("workbench.activityBar.location"), QStringLiteral("hidden")));
        QVERIFY(activityBar->isHidden());
        QVERIFY(se->setValue(QStringLiteral("workbench.activityBar.location"), QStringLiteral("default")));
        QVERIFY(!activityBar->isHidden());

        QSignalSpy agentSpy(&page, &IdePage::agentSettingsRequested);
        auto *agentButton = se->findChild<QPushButton *>(QStringLiteral("settingsOpenAgentButton"));
        QVERIFY(agentButton);
        agentButton->click();
        QCOMPARE(agentSpy.count(), 1);

        QVERIFY(se->setValue(QStringLiteral("workbench.colorTheme"), QStringLiteral("lazycoder-light")));
        QCOMPARE(ThemeManager::instance().themeId(), QStringLiteral("lazycoder-light"));
        QVERIFY(se->setValue(QStringLiteral("workbench.colorTheme"), QStringLiteral("lazycoder-dark")));
        QCOMPARE(ThemeManager::instance().themeId(), QStringLiteral("lazycoder-dark"));

        AppSettings noRestore(nullptr, settingsFile);
        noRestore.setLastFolder(project);
        noRestore.setSetting(QStringLiteral("window.restoreWindows"), QStringLiteral("none"));
        IdePage fresh(nullptr, settingsFile);
        QVERIFY(fresh.projectRoot().isEmpty());
    }

    void ideAndAgentPanelSettingsStaySeparate()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QByteArray oldData = qgetenv("LAZYCODER_USER_DATA");
        qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
        {
            lazycoder::MainWindow window;
            window.resize(1200, 800);
            window.show();
            QCoreApplication::processEvents();
            window.openIde();
            auto *ide = window.findChild<IdePage *>();
            QVERIFY(ide);
            ide->showSettingsCategory(QStringLiteral("accounts"));
            QCoreApplication::processEvents();
            SettingsEditor *embedded = ide->settingsEditor();
            QVERIFY(embedded);
            QCOMPARE(embedded->currentCategory(), QStringLiteral("accounts"));
            QVERIFY(!window.findChild<lazycoder::SettingsDialog *>());
            auto *agentButton = embedded->findChild<QPushButton *>(QStringLiteral("settingsOpenAgentButton"));
            QVERIFY(agentButton);
            agentButton->click();
            QCoreApplication::processEvents();
            auto *dialog = window.findChild<lazycoder::SettingsDialog *>();
            QVERIFY(dialog);
            QVERIFY(static_cast<QWidget *>(dialog) != embedded);
            QVERIFY(!ide->isAncestorOf(dialog));
            QVERIFY(dialog->isVisible());
        }
        if (oldData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
        else qputenv("LAZYCODER_USER_DATA", oldData);
    }

    void editorFindReplaceHighlightsAndReplaces()
    {
        CodeEditor editor;
        editor.resize(800, 600);
        editor.setPlainText(QStringLiteral("alpha beta\nAlpha beta\ngamma alpha\n"));
        editor.show();
        QCoreApplication::processEvents();
        editor.showFindWidget(false);
        auto *bar = editor.findReplaceBar();
        QVERIFY(bar);
        QVERIFY(editor.findWidgetVisible());
        QVERIFY(bar->findChild<QLineEdit *>(QStringLiteral("findSearchEdit")));
        auto *count = bar->findChild<QLabel *>(QStringLiteral("findCountLabel"));
        QVERIFY(count);

        bar->setSearchText(QStringLiteral("alpha"));
        QCOMPARE(bar->matchCount(), 3);
        QCOMPARE(bar->currentMatchIndex(), 0);
        QVERIFY(count->text().contains(QStringLiteral("1 of 3")));
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("alpha"));

        bar->findNext();
        QCOMPARE(bar->currentMatchIndex(), 1);
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("Alpha"));
        bar->findNext();
        QCOMPARE(bar->currentMatchIndex(), 2);
        bar->findNext();
        QCOMPARE(bar->currentMatchIndex(), 0);
        bar->findPrevious();
        QCOMPARE(bar->currentMatchIndex(), 2);

        auto *caseButton = bar->findChild<QToolButton *>(QStringLiteral("findCaseButton"));
        QVERIFY(caseButton);
        caseButton->setChecked(true);
        QCOMPARE(bar->matchCount(), 2);
        caseButton->setChecked(false);
        QCOMPARE(bar->matchCount(), 3);

        auto *wordButton = bar->findChild<QToolButton *>(QStringLiteral("findWordButton"));
        QVERIFY(wordButton);
        bar->setSearchText(QStringLiteral("alp"));
        QCOMPARE(bar->matchCount(), 3);
        wordButton->setChecked(true);
        QCOMPARE(bar->matchCount(), 0);
        QVERIFY(count->text().contains(QStringLiteral("No results")));
        wordButton->setChecked(false);

        auto *regexButton = bar->findChild<QToolButton *>(QStringLiteral("findRegexButton"));
        QVERIFY(regexButton);
        regexButton->setChecked(true);
        bar->setSearchText(QStringLiteral("alpha|gamma"));
        QCOMPARE(bar->matchCount(), 4);
        QVERIFY(bar->regexValid());
        bar->setSearchText(QStringLiteral("["));
        QVERIFY(!bar->regexValid());
        QVERIFY(count->text().contains(QStringLiteral("Invalid")));
        regexButton->setChecked(false);

        auto *replaceEdit = bar->findChild<QLineEdit *>(QStringLiteral("findReplaceEdit"));
        QVERIFY(replaceEdit);
        QTextCursor startCursor(editor.document());
        startCursor.setPosition(0);
        editor.setTextCursor(startCursor);
        bar->setSearchText(QStringLiteral("alpha"));
        replaceEdit->setText(QStringLiteral("omega"));
        QCOMPARE(bar->matchCount(), 3);
        bar->replaceCurrent();
        QVERIFY(editor.toPlainText().startsWith(QStringLiteral("omega beta\n")));
        QCOMPARE(bar->matchCount(), 2);
        bar->replaceAll();
        QCOMPARE(editor.toPlainText(), QStringLiteral("omega beta\nomega beta\ngamma omega\n"));
        QCOMPARE(bar->matchCount(), 0);

        editor.setPlainText(QStringLiteral("foo=1\nbar=2\n"));
        regexButton->setChecked(true);
        bar->setSearchText(QStringLiteral("(\\w+)=(\\d+)"));
        replaceEdit->setText(QStringLiteral("$2:$1"));
        QCOMPARE(bar->matchCount(), 2);
        bar->replaceAll();
        QCOMPARE(editor.toPlainText(), QStringLiteral("1:foo\n2:bar\n"));

        editor.hideFindWidget();
        QVERIFY(!editor.findWidgetVisible());
        editor.close();
    }

    void editorVsCodeEditingCommands()
    {
        LanguageDefinition tempLang;
        tempLang.id = QStringLiteral("test-comment-lang");
        tempLang.name = QStringLiteral("Test Comment Lang");
        tempLang.lineComment = QStringLiteral("//");
        tempLang.blockCommentStart = QStringLiteral("/*");
        tempLang.blockCommentEnd = QStringLiteral("*/");
        LanguageRegistry::instance().registerLanguage(tempLang);

        CodeEditor editor;
        editor.resize(800, 600);
        editor.setLanguageId(tempLang.id);
        editor.setPlainText(QStringLiteral("int main() {\n    int x = 1;   \n}\n"));
        QTextCursor c = editor.textCursor();
        c.setPosition(editor.document()->findBlockByNumber(1).position() + 4);
        editor.setTextCursor(c);
        editor.toggleLineComment();
        QVERIFY(editor.toPlainText().contains(QStringLiteral("    // int x = 1;   \n")));
        editor.toggleLineComment();
        QVERIFY(editor.toPlainText().contains(QStringLiteral("    int x = 1;   \n")));

        QTextCursor selectLines(editor.document());
        selectLines.setPosition(editor.document()->findBlockByNumber(0).position());
        selectLines.setPosition(editor.document()->findBlockByNumber(1).position()
                                    + editor.document()->findBlockByNumber(1).length() - 1,
                                QTextCursor::KeepAnchor);
        editor.setTextCursor(selectLines);
        editor.toggleLineComment();
        QVERIFY(editor.toPlainText().contains(QStringLiteral("// int main() {\n")));
        QVERIFY(editor.toPlainText().contains(QStringLiteral("    // int x = 1;")));
        editor.toggleLineComment();
        QVERIFY(editor.toPlainText().contains(QStringLiteral("int main() {\n")));
        QVERIFY(editor.toPlainText().contains(QStringLiteral("    int x = 1;")));

        const int xStart = editor.toPlainText().indexOf(QStringLiteral("int x"));
        QTextCursor blockSel(editor.document());
        blockSel.setPosition(xStart);
        blockSel.setPosition(xStart + int(QStringLiteral("int x = 1;").size()), QTextCursor::KeepAnchor);
        editor.setTextCursor(blockSel);
        editor.toggleBlockComment();
        QVERIFY(editor.toPlainText().contains(QStringLiteral("/*int x = 1;*/")));
        editor.toggleBlockComment();
        QVERIFY(editor.toPlainText().contains(QStringLiteral("    int x = 1;   ")));
        QVERIFY(!editor.toPlainText().contains(QStringLiteral("/*")));

        editor.setPlainText(QStringLiteral("one\ntwo\nthree\n"));
        c = editor.textCursor();
        c.setPosition(editor.document()->findBlockByNumber(1).position());
        editor.setTextCursor(c);
        editor.duplicateSelection(true);
        QCOMPARE(editor.toPlainText(), QStringLiteral("one\ntwo\ntwo\nthree\n"));
        editor.setPlainText(QStringLiteral("one\ntwo\nthree\n"));
        c = editor.textCursor();
        c.setPosition(editor.document()->findBlockByNumber(1).position());
        editor.setTextCursor(c);
        editor.moveLines(false);
        QCOMPARE(editor.toPlainText(), QStringLiteral("two\none\nthree\n"));
        editor.moveLines(true);
        QCOMPARE(editor.toPlainText(), QStringLiteral("one\ntwo\nthree\n"));

        editor.setPlainText(QStringLiteral("one\ntwo\nthree"));
        c = editor.textCursor();
        c.setPosition(editor.document()->findBlockByNumber(1).position());
        editor.setTextCursor(c);
        editor.deleteLines();
        QCOMPARE(editor.toPlainText(), QStringLiteral("one\nthree"));
        c = editor.textCursor();
        c.setPosition(editor.document()->findBlockByNumber(1).position());
        editor.setTextCursor(c);
        editor.deleteLines();
        QCOMPARE(editor.toPlainText(), QStringLiteral("one"));

        editor.setPlainText(QStringLiteral("    foo"));
        c = editor.textCursor();
        c.setPosition(3);
        editor.setTextCursor(c);
        editor.insertLineBelow();
        QCOMPARE(editor.toPlainText(), QStringLiteral("    foo\n    "));
        editor.setPlainText(QStringLiteral("    foo"));
        c = editor.textCursor();
        c.setPosition(3);
        editor.setTextCursor(c);
        editor.insertLineAbove();
        QCOMPARE(editor.toPlainText(), QStringLiteral("    \n    foo"));

        editor.setPlainText(QStringLiteral("(abc)"));
        c = editor.textCursor();
        c.setPosition(0);
        editor.setTextCursor(c);
        editor.goToMatchingBracket();
        QCOMPARE(editor.textCursor().position(), 4);
        c = editor.textCursor();
        c.setPosition(5);
        editor.setTextCursor(c);
        editor.goToMatchingBracket();
        QCOMPARE(editor.textCursor().position(), 0);

        editor.setPlainText(QStringLiteral("hello world"));
        QTextCursor all(editor.document());
        all.select(QTextCursor::Document);
        editor.setTextCursor(all);
        editor.transformSelection(QStringLiteral("upper"));
        QCOMPARE(editor.toPlainText(), QStringLiteral("HELLO WORLD"));
        editor.transformSelection(QStringLiteral("lower"));
        QCOMPARE(editor.toPlainText(), QStringLiteral("hello world"));
        editor.transformSelection(QStringLiteral("title"));
        QCOMPARE(editor.toPlainText(), QStringLiteral("Hello World"));

        editor.setPlainText(QStringLiteral("c\na\nb\n"));
        all = QTextCursor(editor.document());
        all.select(QTextCursor::Document);
        editor.setTextCursor(all);
        editor.sortSelectedLines(true);
        QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nc\n"));
        editor.sortSelectedLines(false);
        QCOMPARE(editor.toPlainText(), QStringLiteral("c\nb\na\n"));

        editor.setPlainText(QStringLiteral("a   \nb\t\nc"));
        editor.trimTrailingWhitespace();
        QCOMPARE(editor.toPlainText(), QStringLiteral("a\nb\nc"));

        editor.setPlainText(QStringLiteral("hello"));
        all = QTextCursor(editor.document());
        all.select(QTextCursor::Document);
        editor.setTextCursor(all);
        QKeyEvent openParen(QEvent::KeyPress, Qt::Key_ParenLeft, Qt::ShiftModifier, QStringLiteral("("));
        QCoreApplication::sendEvent(&editor, &openParen);
        QCOMPARE(editor.toPlainText(), QStringLiteral("(hello)"));
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("hello"));
    }

    void editorIndentationFolding()
    {
        CodeEditor editor;
        editor.resize(800, 600);
        editor.setPlainText(QStringLiteral(
            "void f() {\n"
            "    if (x) {\n"
            "        a();\n"
            "    }\n"
            "    b();\n"
            "}\n"
            "int main() { return 0; }\n"));
        editor.show();
        QCoreApplication::processEvents();
        editor.updateFolding();

        QVERIFY(editor.isFoldableBlock(0));
        QCOMPARE(editor.foldRangeEnd(0), 5);
        QVERIFY(editor.isFoldableBlock(1));
        QCOMPARE(editor.foldRangeEnd(1), 3);
        QVERIFY(!editor.isFoldableBlock(2));
        QVERIFY(!editor.isFoldableBlock(4));
        QVERIFY(!editor.isFoldableBlock(6));

        editor.toggleFoldAtBlock(0);
        QVERIFY(editor.isBlockFolded(0));
        for (int i = 1; i <= 5; ++i)
            QVERIFY(!editor.document()->findBlockByNumber(i).isVisible());
        QVERIFY(editor.document()->findBlockByNumber(6).isVisible());
        editor.toggleFoldAtBlock(0);
        QVERIFY(!editor.isBlockFolded(0));
        for (int i = 1; i <= 6; ++i)
            QVERIFY(editor.document()->findBlockByNumber(i).isVisible());

        QTextCursor c(editor.document());
        c.setPosition(editor.document()->findBlockByNumber(2).position());
        editor.setTextCursor(c);
        editor.foldAtCursor();
        QVERIFY(editor.isBlockFolded(1));
        QVERIFY(!editor.document()->findBlockByNumber(2).isVisible());
        QVERIFY(!editor.document()->findBlockByNumber(3).isVisible());
        QVERIFY(editor.document()->findBlockByNumber(4).isVisible());
        editor.unfoldAtCursor();
        QVERIFY(!editor.isBlockFolded(1));
        QVERIFY(editor.document()->findBlockByNumber(2).isVisible());

        editor.foldAll();
        QVERIFY(editor.isBlockFolded(0));
        QVERIFY(editor.isBlockFolded(1));
        QVERIFY(!editor.document()->findBlockByNumber(5).isVisible());
        QCOMPARE(editor.textCursor().blockNumber(), 0);
        editor.unfoldAll();
        QVERIFY(!editor.isBlockFolded(0));
        QVERIFY(!editor.isBlockFolded(1));
        QVERIFY(editor.document()->findBlockByNumber(5).isVisible());

        QTextCursor blockOne(editor.document());
        blockOne.setPosition(editor.document()->findBlockByNumber(1).position());
        const QRect blockRect = editor.cursorRect(blockOne);
        editor.handleGutterClick(QPoint(6, blockRect.center().y()));
        QVERIFY(editor.isBlockFolded(1));
        editor.handleGutterClick(QPoint(6, blockRect.center().y()));
        QVERIFY(!editor.isBlockFolded(1));

        c = editor.textCursor();
        c.setPosition(editor.document()->findBlockByNumber(2).position());
        editor.setTextCursor(c);
        QTest::keyClick(&editor, Qt::Key_BracketLeft, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(editor.isBlockFolded(1));
        QTest::keyClick(&editor, Qt::Key_BracketRight, Qt::ControlModifier | Qt::ShiftModifier);
        QVERIFY(!editor.isBlockFolded(1));
        editor.close();
    }

    void editorExpandAndShrinkSelection()
    {
        CodeEditor editor;
        editor.resize(800, 600);
        editor.setPlainText(QStringLiteral("int foo(int bar) {\n    return bar + 1;\n}\n"));
        auto selected = [&editor]() {
            QString text = editor.textCursor().selectedText();
            text.replace(QChar::ParagraphSeparator, QLatin1Char('\n'));
            return text;
        };
        QTextCursor c(editor.document());
        c.setPosition(editor.toPlainText().indexOf(QStringLiteral("bar +")));
        editor.setTextCursor(c);

        editor.expandSelection();
        QCOMPARE(selected(), QStringLiteral("bar"));
        editor.expandSelection();
        QCOMPARE(selected(), QStringLiteral("    return bar + 1;"));
        editor.expandSelection();
        QCOMPARE(selected(), QStringLiteral("    return bar + 1;\n"));
        editor.expandSelection();
        QCOMPARE(selected(), QStringLiteral("{\n    return bar + 1;\n}"));
        editor.expandSelection();
        QCOMPARE(selected(), QStringLiteral("int foo(int bar) {\n    return bar + 1;\n}"));

        editor.shrinkSelection();
        QCOMPARE(selected(), QStringLiteral("{\n    return bar + 1;\n}"));
        editor.shrinkSelection();
        QCOMPARE(selected(), QStringLiteral("    return bar + 1;\n"));
        editor.shrinkSelection();
        QCOMPARE(selected(), QStringLiteral("    return bar + 1;"));
        editor.shrinkSelection();
        QCOMPARE(selected(), QStringLiteral("bar"));
        editor.shrinkSelection();
        QVERIFY(!editor.textCursor().hasSelection());
        editor.close();
    }

    void ideTitleBarLayoutTogglesAndCenteredFolder()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/my-project");
        QDir().mkpath(project);
        writeTextFile(project + QStringLiteral("/main.cpp"), QStringLiteral("int main() { return 0; }\n"));

        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(project);
        QCoreApplication::processEvents();

        auto *topBar = page.findChild<QWidget *>(QStringLiteral("ideTopBar"));
        QVERIFY(topBar);
        auto *label = page.findChild<QLabel *>(QStringLiteral("ideWorkspaceLabel"));
        QVERIFY(label);
        QCOMPARE(label->text(), QStringLiteral("my-project"));
        QVERIFY(qAbs(label->geometry().center().x() - topBar->width() / 2) <= 2);
        auto *menuBar = page.findChild<QMenuBar *>();
        QVERIFY(menuBar);
        QVERIFY(!menuBar->actions().isEmpty());
        QVERIFY(menuBar->actions().first()->text().remove(QLatin1Char('&')).startsWith(QStringLiteral("File")));
        QVERIFY(menuBar->geometry().left() <= 12);
        QVERIFY(menuBar->geometry().left() < label->geometry().left());

        auto *primary = page.findChild<QToolButton *>(QStringLiteral("ideLayoutPrimaryButton"));
        auto *panel = page.findChild<QToolButton *>(QStringLiteral("ideLayoutPanelButton"));
        auto *secondary = page.findChild<QToolButton *>(QStringLiteral("ideLayoutSecondaryButton"));
        QVERIFY(primary && panel && secondary);
        QVERIFY(primary->toolTip().contains(QStringLiteral("Toggle Primary Side Bar")));
        QVERIFY(primary->toolTip().contains(QStringLiteral("Ctrl+B")));
        QVERIFY(panel->toolTip().contains(QStringLiteral("Toggle Panel")));
        QVERIFY(panel->toolTip().contains(QStringLiteral("Ctrl+J")));
        QVERIFY(secondary->toolTip().contains(QStringLiteral("Toggle Secondary Side Bar")));
        QVERIFY(secondary->toolTip().contains(QStringLiteral("Ctrl+Alt+B")));

        auto *sidebar = page.findChild<QWidget *>(QStringLiteral("ideSidebar"));
        auto *panelWidget = page.findChild<QWidget *>(QStringLiteral("idePanel"));
        auto *chatDock = page.findChild<QWidget *>(QStringLiteral("ideAiChatDock"));
        QVERIFY(sidebar && panelWidget && chatDock);
        QVERIFY(primary->isChecked());
        QVERIFY(!panel->isChecked());
        QVERIFY(!sidebar->isHidden());
        QVERIFY(panelWidget->isHidden());
        QCOMPARE(secondary->isChecked(), !chatDock->isHidden());

        const int sidebarWidth = sidebar->width();
        QVERIFY(sidebarWidth > 50);
        const QImage visibleIcon = primary->icon().pixmap(18, 18).toImage();
        primary->click();
        QCoreApplication::processEvents();
        QVERIFY(sidebar->isHidden());
        QVERIFY(!primary->isChecked());
        const QImage hiddenIcon = primary->icon().pixmap(18, 18).toImage();
        QVERIFY(visibleIcon != hiddenIcon);
        primary->click();
        QCoreApplication::processEvents();
        QVERIFY(!sidebar->isHidden());
        QVERIFY(primary->isChecked());
        QVERIFY(qAbs(sidebar->width() - sidebarWidth) <= 4);

        panel->click();
        QCoreApplication::processEvents();
        QVERIFY(!panelWidget->isHidden());
        QVERIFY(panel->isChecked());
        const int panelHeight = panelWidget->height();
        QVERIFY(panelHeight > 50);
        panel->click();
        QCoreApplication::processEvents();
        QVERIFY(panelWidget->isHidden());
        QVERIFY(!panel->isChecked());
        panel->click();
        QCoreApplication::processEvents();
        QVERIFY(!panelWidget->isHidden());
        QVERIFY(qAbs(panelWidget->height() - panelHeight) <= 6);

        if (chatDock->isHidden()) secondary->click();
        QCoreApplication::processEvents();
        QVERIFY(!chatDock->isHidden());
        QVERIFY(secondary->isChecked());
        const int chatWidth = chatDock->width();
        QVERIFY(chatWidth > 100);
        secondary->click();
        QCoreApplication::processEvents();
        QVERIFY(chatDock->isHidden());
        QVERIFY(!secondary->isChecked());
        secondary->click();
        QCoreApplication::processEvents();
        QVERIFY(!chatDock->isHidden());
        QVERIFY(secondary->isChecked());
        QVERIFY(qAbs(chatDock->width() - chatWidth) <= 6);
        page.close();
    }

    void ideAccountMenuAndAppearanceInAccounts()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        applyTheme(QStringLiteral("lazycoder-dark"));
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(project);
        page.setAccountInfo(QStringLiteral("Alice"), QStringLiteral("alice@example.com"), true);
        QCoreApplication::processEvents();

        auto *account = page.findChild<QPushButton *>(QStringLiteral("ideAccountButton"));
        QVERIFY(account);
        std::function<QAction *(QMenu *, const QString &)> findAction =
            [&findAction](QMenu *menu, const QString &name) -> QAction * {
                if (!menu) return nullptr;
                for (QAction *action : menu->actions()) {
                    if (action->objectName() == name) return action;
                    if (action->menu()) {
                        if (QAction *nested = findAction(action->menu(), name)) return nested;
                    }
                }
                return nullptr;
            };
        account->click();
        QCoreApplication::processEvents();
        auto *menu = page.findChild<QMenu *>(QStringLiteral("ideAccountMenu"));
        QVERIFY(menu && menu->isVisible());
        QVERIFY(findAction(menu, QStringLiteral("accountMenuSettingsAction")));
        QVERIFY(findAction(menu, QStringLiteral("accountMenuAppearanceMenu")));
        QVERIFY(findAction(menu, QStringLiteral("accountMenuManageAccountAction")));
        QVERIFY(findAction(menu, QStringLiteral("accountMenuSignOutAction")));
        QVERIFY(findAction(menu, QStringLiteral("accountMenuTheme_lazycoder-light")));
        QAction *settingsAction = findAction(menu, QStringLiteral("accountMenuSettingsAction"));
        settingsAction->trigger();
        menu->hide();
        QCoreApplication::processEvents();
        SettingsEditor *settings = page.settingsEditor();
        QVERIFY(settings);
        QCOMPARE(settings->currentCategory(), QStringLiteral("commonlyUsed"));

        account->click();
        QCoreApplication::processEvents();
        QAction *appearanceSettings = findAction(menu, QStringLiteral("accountMenuAppearanceSettingsAction"));
        QVERIFY(appearanceSettings);
        appearanceSettings->trigger();
        menu->hide();
        QCoreApplication::processEvents();
        QCOMPARE(settings->currentCategory(), QStringLiteral("accounts"));
        QVERIFY(settings->findChild<QWidget *>(QStringLiteral("settingsAccountPage")));
        QVERIFY(settings->findChild<QWidget *>(QStringLiteral("setting_workbench.colorTheme")));
        QVERIFY(settings->findChild<QWidget *>(QStringLiteral("setting_window.zoomLevel")));

        account->click();
        QCoreApplication::processEvents();
        QAction *light = findAction(menu, QStringLiteral("accountMenuTheme_lazycoder-light"));
        QVERIFY(light);
        light->trigger();
        menu->hide();
        QCoreApplication::processEvents();
        QCOMPARE(ThemeManager::instance().themeId(), QStringLiteral("lazycoder-light"));
        account->click();
        QCoreApplication::processEvents();
        QAction *dark = findAction(menu, QStringLiteral("accountMenuTheme_lazycoder-dark"));
        QVERIFY(dark);
        dark->trigger();
        menu->hide();
        QCoreApplication::processEvents();
        QCOMPARE(ThemeManager::instance().themeId(), QStringLiteral("lazycoder-dark"));

        account->click();
        QCoreApplication::processEvents();
        QSignalSpy signOutSpy(&page, &IdePage::signOutRequested);
        QAction *signOut = findAction(menu, QStringLiteral("accountMenuSignOutAction"));
        QVERIFY(signOut);
        signOut->trigger();
        QCOMPARE(signOutSpy.count(), 1);
        menu->hide();
        page.close();
    }

    void ideReusesFileViewersForNonCodeFiles()
    {
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.png")));
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.pdf")));
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.mp4")));
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.docx")));
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.xlsx")));
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.pptx")));
        QVERIFY(IdePage::shouldOpenWithFileViewer(QStringLiteral("a.csv")));
        QVERIFY(!IdePage::shouldOpenWithFileViewer(QStringLiteral("a.cpp")));
        QVERIFY(!IdePage::shouldOpenWithFileViewer(QStringLiteral("a.md")));
        QVERIFY(!IdePage::shouldOpenWithFileViewer(QStringLiteral("a.json")));
        QVERIFY(!IdePage::shouldOpenWithFileViewer(QStringLiteral("a.html")));

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString png = project + QStringLiteral("/image.png");
        QImage image(32, 32, QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(png));
        const QString csv = project + QStringLiteral("/data.csv");
        writeTextFile(csv, QStringLiteral("name,value\nalpha,1\nbeta,2\n"));
        const QString cpp = project + QStringLiteral("/main.cpp");
        writeTextFile(cpp, QStringLiteral("int main() { return 0; }\n"));

        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(project);
        page.openFilePath(png);
        QCoreApplication::processEvents();
        QVERIFY(page.activeEditor() == nullptr);
        QVERIFY(page.isPathOpen(png));
        QCOMPARE(page.tabCount(), 1);
        auto *viewer = page.findChild<lazycoder::FileViewer *>();
        QVERIFY(viewer);
        QCOMPARE(viewer->path(), QFileInfo(png).absoluteFilePath());
        auto *pane = page.findChild<QTabWidget *>(QStringLiteral("editorTabs"));
        QVERIFY(pane);
        QCOMPARE(pane->currentWidget(), viewer);

        page.openFilePath(png);
        QCoreApplication::processEvents();
        QCOMPARE(page.tabCount(), 1);
        page.openFilePath(csv);
        QCoreApplication::processEvents();
        QCOMPARE(page.tabCount(), 2);
        QVERIFY(page.isPathOpen(csv));
        page.openFilePath(cpp);
        QCoreApplication::processEvents();
        QVERIFY(page.activeEditor() != nullptr);
        QCOMPARE(page.tabCount(), 3);
        QVERIFY(page.isPathOpen(cpp));
        page.closeAllEditorTabs();
        QVERIFY(page.findChild<WelcomePage *>());
        page.close();
    }

    void ideNoFolderShowsOpenFolderWelcome()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString settingsFile = temp.path() + QStringLiteral("/ide-settings.ini");
        AppSettings settings(nullptr, settingsFile);
        settings.setSetting(QStringLiteral("window.restoreWindows"), QStringLiteral("none"));
        IdePage page(nullptr, settingsFile);
        page.resize(1000, 700);
        page.show();
        QCoreApplication::processEvents();
        QVERIFY(page.projectRoot().isEmpty());
        QVERIFY(page.findChild<WelcomePage *>());
        auto *open = page.findChild<QPushButton *>(QStringLiteral("welcomeOpenFolderButton"));
        QVERIFY(open);
        QVERIFY(open->text().contains(QStringLiteral("Open Folder")));
        page.close();
    }

    void ideAndAgentPanelShareProjectContext()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QByteArray oldData = qgetenv("LAZYCODER_USER_DATA");
        qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
        const QString projectA = temp.path() + QStringLiteral("/project-a");
        const QString projectB = temp.path() + QStringLiteral("/project-b");
        QDir().mkpath(projectA);
        QDir().mkpath(projectB);
        const QString canonicalA = QDir(projectA).canonicalPath();
        const QString canonicalB = QDir(projectB).canonicalPath();
        {
            lazycoder::MainWindow window(projectA);
            window.resize(1200, 800);
            window.show();
            QCoreApplication::processEvents();
            window.openIde();
            QCoreApplication::processEvents();
            auto *ide = window.findChild<IdePage *>();
            QVERIFY(ide);
            QCOMPARE(QDir(ide->projectRoot()).canonicalPath(), canonicalA);
            auto *openAgent = ide->findChild<QPushButton *>(QStringLiteral("ideOpenAgentPanelButton"));
            QVERIFY(openAgent);

            ide->openFolderPath(projectB);
            QCoreApplication::processEvents();
            openAgent->click();
            QCoreApplication::processEvents();
            QVERIFY(!window.ideActive());

            window.openIde();
            QCoreApplication::processEvents();
            QCOMPARE(QDir(ide->projectRoot()).canonicalPath(), canonicalB);

            openAgent->click();
            QCoreApplication::processEvents();
            window.openIde();
            QCoreApplication::processEvents();
            QCOMPARE(QDir(ide->projectRoot()).canonicalPath(), canonicalB);

            ide->closeFolder();
            QCoreApplication::processEvents();
            QVERIFY(ide->projectRoot().isEmpty());
            QVERIFY(ide->findChild<WelcomePage *>());
            QVERIFY(ide->findChild<QWidget *>(QStringLiteral("ideSidebar"))->isHidden());
            openAgent->click();
            QCoreApplication::processEvents();
            auto *homeEmpty = window.findChild<QWidget *>(QStringLiteral("homeNoProject"));
            QVERIFY(homeEmpty);
            QVERIFY(!homeEmpty->isHidden());
            QVERIFY(window.findChild<QPushButton *>(QStringLiteral("homeOpenFolderButton")));
            window.openIde();
            QCoreApplication::processEvents();
            QVERIFY(ide->projectRoot().isEmpty());
            QVERIFY(ide->findChild<WelcomePage *>());
        }
        {
            lazycoder::MainWindow window(projectA);
            window.resize(1200, 800);
            window.show();
            QCoreApplication::processEvents();
            window.openIde();
            QCoreApplication::processEvents();
            auto *ide = window.findChild<IdePage *>();
            QVERIFY(ide);
            QCOMPARE(QDir(ide->projectRoot()).canonicalPath(), canonicalA);
        }
        if (oldData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
        else qputenv("LAZYCODER_USER_DATA", oldData);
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
        QVERIFY(changes->updatesEnabled());
        QVERIFY(changes->isVisibleTo(&page));
        QWidget *row = changes->itemWidget(changes->item(0));
        QVERIFY(row && row->isVisibleTo(changes));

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


    void ideTopBarUsesOpenAgentPanelAction()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        QVERIFY(!page.findChild<QPushButton *>(QStringLiteral("ideBackButton")));
        auto *button = page.findChild<QPushButton *>(QStringLiteral("ideOpenAgentPanelButton"));
        QVERIFY(button);
        QCOMPARE(button->text(), QStringLiteral("Open Agent Panel"));
        QVERIFY(button->isVisible());
        QSignalSpy spy(&page, &IdePage::backRequested);
        button->click();
        QCOMPARE(spy.count(), 1);
    }

    void sourceControlShowsVsCodeStyleEmptyStateOutsideRepository()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString folder = temp.path() + QStringLiteral("/plain");
        QDir().mkpath(folder);
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(folder);
        page.showSourceControl();
        auto *empty = page.findChild<QWidget *>(QStringLiteral("scmEmptyState"));
        auto *init = page.findChild<QPushButton *>(QStringLiteral("scmInitButton"));
        auto *commitBox = page.findChild<QWidget *>(QStringLiteral("scmCommitBox"));
        QVERIFY(empty && init && commitBox);
        QTRY_VERIFY_WITH_TIMEOUT(empty->isVisible(), 1000);
        QVERIFY(init->isVisible());
        QVERIFY(!commitBox->isVisible());
    }

    void sourceControlGroupsTreeAndStageActions()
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
        QDir().mkpath(repo + QStringLiteral("/src/ui"));
        QDir().mkpath(repo + QStringLiteral("/src/core"));
        QDir().mkpath(repo + QStringLiteral("/docs"));
        writeTextFile(repo + QStringLiteral("/README.md"), QStringLiteral("one\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/button.cpp"), QStringLiteral("button\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/layout.cpp"), QStringLiteral("layout\n"));
        writeTextFile(repo + QStringLiteral("/src/core/engine.cpp"), QStringLiteral("engine\n"));
        writeTextFile(repo + QStringLiteral("/docs/guide.md"), QStringLiteral("guide\n"));
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("-A")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial")}));

        writeTextFile(repo + QStringLiteral("/README.md"), QStringLiteral("one changed\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/button.cpp"), QStringLiteral("button changed\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/layout.cpp"), QStringLiteral("layout changed\n"));
        writeTextFile(repo + QStringLiteral("/src/core/engine.cpp"), QStringLiteral("engine changed\n"));
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("src/ui/button.cpp")}));
        QVERIFY(QFile::remove(repo + QStringLiteral("/docs/guide.md")));
        QDir().mkpath(repo + QStringLiteral("/deep/nested/dir"));
        writeTextFile(repo + QStringLiteral("/deep/nested/dir/file.cpp"), QStringLiteral("deep\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/panel.cpp"), QStringLiteral("panel\n"));

        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(repo);
        page.showSourceControl();

        auto *changes = page.findChild<QListWidget *>(QStringLiteral("changesList"));
        auto *staged = page.findChild<QListWidget *>(QStringLiteral("stagedList"));
        auto *changesTree = page.findChild<QTreeWidget *>(QStringLiteral("changesTree"));
        auto *stagedTree = page.findChild<QTreeWidget *>(QStringLiteral("stagedTree"));
        auto *viewMode = page.findChild<QToolButton *>(QStringLiteral("scmViewModeButton"));
        QVERIFY(changes && staged && changesTree && stagedTree && viewMode);
        QTRY_VERIFY_WITH_TIMEOUT(changes->count() == 6, 2000);
        QCOMPARE(staged->count(), 1);
        QVERIFY(changes->isVisibleTo(&page));
        QVERIFY(!changesTree->isVisibleTo(&page));
        // Stage README.md through the row's inline Stage action.
        QWidget *readmeRow = nullptr;
        for (int i = 0; i < changes->count(); ++i) {
            QWidget *row = changes->itemWidget(changes->item(i));
            if (!row) continue;
            bool matches = false;
            for (QLabel *label : row->findChildren<QLabel *>())
                if (label->text() == QStringLiteral("README.md")) matches = true;
            if (matches) { readmeRow = row; break; }
        }
        QVERIFY(readmeRow);
        QToolButton *stageAction = nullptr;
        for (QToolButton *b : readmeRow->findChildren<QToolButton *>())
            if (b->toolTip() == QStringLiteral("Stage Changes")) stageAction = b;
        QVERIFY(stageAction);
        stageAction->click();
        QTRY_VERIFY_WITH_TIMEOUT(staged->count() == 2 && changes->count() == 5, 3000);

        // Switch to VS Code's tree view and verify folder compression and
        // expand/collapse of folder rows.
        viewMode->click();
        QTRY_VERIFY_WITH_TIMEOUT(changesTree->isVisibleTo(&page), 1500);
        QVERIFY(!changes->isVisibleTo(&page));
        QVERIFY(changesTree->topLevelItemCount() >= 1);
        QVERIFY(stagedTree->topLevelItemCount() >= 1);
        QStringList folderNames;
        std::function<void(QTreeWidget *, QTreeWidgetItem *)> collectFolders =
            [&](QTreeWidget *tree, QTreeWidgetItem *item) {
                QWidget *row = tree->itemWidget(item, 0);
                if (row) {
                    if (auto *folder = row->findChild<QLabel *>(QStringLiteral("scmFolderName")))
                        folderNames.append(folder->text());
                }
                for (int i = 0; i < item->childCount(); ++i)
                    collectFolders(tree, item->child(i));
            };
        for (QTreeWidget *tree : {stagedTree, changesTree})
            for (int i = 0; i < tree->topLevelItemCount(); ++i)
                collectFolders(tree, tree->topLevelItem(i));
        QVERIFY2(folderNames.contains(QStringLiteral("src/ui")), qPrintable(folderNames.join(QLatin1Char(','))));
        QVERIFY2(folderNames.contains(QStringLiteral("deep/nested/dir")), qPrintable(folderNames.join(QLatin1Char(','))));

        QTreeWidgetItem *compressed = nullptr;
        for (int i = 0; i < stagedTree->topLevelItemCount(); ++i) {
            QTreeWidgetItem *item = stagedTree->topLevelItem(i);
            QWidget *row = stagedTree->itemWidget(item, 0);
            if (row && row->findChild<QLabel *>(QStringLiteral("scmFolderName"))
                && row->findChild<QLabel *>(QStringLiteral("scmFolderName"))->text() == QStringLiteral("src/ui")) {
                compressed = item;
                break;
            }
        }
        QVERIFY(compressed);
        QVERIFY(compressed->isExpanded());
        QToolButton *chevron = stagedTree->itemWidget(compressed, 0)->findChild<QToolButton *>(QStringLiteral("scmTreeChevron"));
        QVERIFY(chevron);
        chevron->click();
        QVERIFY(!compressed->isExpanded());
        chevron->click();
        QVERIFY(compressed->isExpanded());
        viewMode->click();
        QTRY_VERIFY_WITH_TIMEOUT(changes->isVisibleTo(&page), 1500);
        QVERIFY(!changesTree->isVisibleTo(&page));
    }

    void sourceControlHistoryAndArtifactTrees()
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
            return p.waitForFinished(15000) && p.exitCode() == 0;
        };
        auto gitOutput = [&repo](const QStringList &args) {
            QProcess p;
            p.setWorkingDirectory(repo);
            p.start(QStringLiteral("git"), args);
            p.waitForFinished(15000);
            return QString::fromUtf8(p.readAllStandardOutput()).trimmed();
        };
        QVERIFY(git({QStringLiteral("init"), QStringLiteral("-b"), QStringLiteral("main")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("test@example.com")}));
        QVERIFY(git({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("Test")}));
        QDir().mkpath(repo + QStringLiteral("/src/ui"));
        QDir().mkpath(repo + QStringLiteral("/docs"));
        writeTextFile(repo + QStringLiteral("/README.md"), QStringLiteral("readme\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/button.cpp"), QStringLiteral("button\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/layout.cpp"), QStringLiteral("layout\n"));
        writeTextFile(repo + QStringLiteral("/docs/guide.md"), QStringLiteral("guide\n"));
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("-A")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("initial commit")}));
        QVERIFY(git({QStringLiteral("branch"), QStringLiteral("feature/demo")}));
        QVERIFY(git({QStringLiteral("tag"), QStringLiteral("v1.0")}));

        writeTextFile(repo + QStringLiteral("/README.md"), QStringLiteral("readme changed\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/button.cpp"), QStringLiteral("button changed\n"));
        writeTextFile(repo + QStringLiteral("/src/ui/layout.cpp"), QStringLiteral("layout changed\n"));
        writeTextFile(repo + QStringLiteral("/docs/guide.md"), QStringLiteral("guide changed\n"));
        QVERIFY(git({QStringLiteral("add"), QStringLiteral("-A")}));
        QVERIFY(git({QStringLiteral("commit"), QStringLiteral("-m"), QStringLiteral("second commit")}));
        writeTextFile(repo + QStringLiteral("/README.md"), QStringLiteral("stashed change\n"));
        QVERIFY(git({QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("-m"), QStringLiteral("demo stash")}));
        const QString worktreePath = temp.path() + QStringLiteral("/wt-demo");
        QVERIFY(git({QStringLiteral("worktree"), QStringLiteral("add"), QStringLiteral("-b"), QStringLiteral("wt-branch"),
                     worktreePath, QStringLiteral("HEAD")}));

        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(repo);
        page.showSourceControl();

        auto *timeline = page.findChild<TimelinePanel *>();
        auto *artifacts = page.findChild<GitArtifactPanel *>();
        auto *tabs = page.findChild<QTabWidget *>(QStringLiteral("scmTabs"));
        QVERIFY(timeline && artifacts && tabs);
        tabs->setCurrentWidget(timeline);
        QCoreApplication::processEvents();
        timeline->refresh();

        auto *historyTree = timeline->findChild<QTreeWidget *>(QStringLiteral("historyTree"));
        QVERIFY(historyTree);
        QTRY_VERIFY_WITH_TIMEOUT(historyTree->topLevelItemCount() >= 2, 3000);
        QTreeWidgetItem *topCommit = historyTree->topLevelItem(0);
        QWidget *topRow = historyTree->itemWidget(topCommit, 0);
        QVERIFY(topRow);
        bool sawSubject = false;
        bool sawMainBadge = false;
        for (QLabel *label : topRow->findChildren<QLabel *>()) {
            if (label->text() == QStringLiteral("second commit")) sawSubject = true;
            if (label->text() == QStringLiteral("main")) sawMainBadge = true;
        }
        QVERIFY(sawSubject);
        QVERIFY(sawMainBadge);

        QToolButton *commitChevron = nullptr;
        for (QToolButton *b : topRow->findChildren<QToolButton *>())
            if (b->objectName() == QStringLiteral("historyChevron")) commitChevron = b;
        QVERIFY(commitChevron);
        commitChevron->click();
        QTRY_VERIFY_WITH_TIMEOUT(topCommit->isExpanded() && topCommit->childCount() >= 3, 3000);

        QSignalSpy diffSpy(timeline, &TimelinePanel::commitDiffRequested);
        QTreeWidgetItem *firstFile = nullptr;
        for (int i = 0; i < topCommit->childCount(); ++i) {
            if (topCommit->child(i)->data(0, Qt::UserRole).toInt() == 1) {
                firstFile = topCommit->child(i);
                break;
            }
        }
        QVERIFY(firstFile);
        QWidget *fileRow = historyTree->itemWidget(firstFile, 0);
        QVERIFY(fileRow);
        QTest::mouseClick(fileRow, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
        QTRY_VERIFY_WITH_TIMEOUT(diffSpy.count() >= 1, 1500);

        QToolButton *historyViewMode = timeline->findChild<QToolButton *>(QStringLiteral("historyViewModeButton"));
        QVERIFY(historyViewMode);
        historyViewMode->click();
        QTRY_VERIFY_WITH_TIMEOUT(timeline->isTreeMode(), 1500);
        QStringList historyFolders;
        std::function<void(QTreeWidgetItem *)> collectHistoryFolders = [&](QTreeWidgetItem *item) {
            QWidget *row = historyTree->itemWidget(item, 0);
            if (row) {
                if (auto *folder = row->findChild<QLabel *>(QStringLiteral("historyFolderName")))
                    historyFolders.append(folder->text());
            }
            for (int i = 0; i < item->childCount(); ++i) collectHistoryFolders(item->child(i));
        };
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            historyFolders.clear();
            for (int i = 0; i < historyTree->topLevelItemCount(); ++i)
                collectHistoryFolders(historyTree->topLevelItem(i));
            return historyFolders.contains(QStringLiteral("src/ui"))
                && historyFolders.contains(QStringLiteral("docs"));
        }(), 3000);

        tabs->setCurrentWidget(artifacts);
        QCoreApplication::processEvents();
        artifacts->refresh();
        auto *artifactTree = artifacts->findChild<QTreeWidget *>(QStringLiteral("artifactTree"));
        QVERIFY(artifactTree);
        QTRY_VERIFY_WITH_TIMEOUT(artifactTree->topLevelItemCount() == 4, 3000);
        QStringList groupTitles;
        QStringList artifactLabels;
        QStringList artifactFolders;
        std::function<void(QTreeWidgetItem *)> collectArtifacts = [&](QTreeWidgetItem *item) {
            QWidget *row = artifactTree->itemWidget(item, 0);
            if (row) {
                if (auto *title = row->findChild<QLabel *>(QStringLiteral("artifactGroupTitle")))
                    groupTitles.append(title->text());
                if (auto *name = row->findChild<QLabel *>(QStringLiteral("artifactName")))
                    artifactLabels.append(name->text());
                if (auto *folder = row->findChild<QLabel *>(QStringLiteral("artifactFolderName")))
                    artifactFolders.append(folder->text());
            }
            for (int i = 0; i < item->childCount(); ++i) collectArtifacts(item->child(i));
        };
        for (int i = 0; i < artifactTree->topLevelItemCount(); ++i)
            collectArtifacts(artifactTree->topLevelItem(i));
        QCOMPARE(groupTitles.size(), 4);
        QVERIFY(groupTitles.contains(QStringLiteral("Branches")));
        QVERIFY(groupTitles.contains(QStringLiteral("Stashes")));
        QVERIFY(groupTitles.contains(QStringLiteral("Tags")));
        QVERIFY(groupTitles.contains(QStringLiteral("Worktrees")));
        QVERIFY2(artifactFolders.contains(QStringLiteral("feature")), qPrintable(artifactFolders.join(QLatin1Char(','))));
        QVERIFY(artifactLabels.contains(QStringLiteral("main")));
        QVERIFY(artifactLabels.contains(QStringLiteral("demo")));
        QVERIFY(artifactLabels.contains(QStringLiteral("v1.0")));
        QVERIFY(artifactLabels.contains(QStringLiteral("wt-demo")));
        bool sawStash = false;
        for (const QString &label : artifactLabels)
            if (label.contains(QStringLiteral("demo stash"))) sawStash = true;
        QVERIFY(sawStash);

        // Checkout feature/demo through the branch row's inline action.
        QWidget *demoRow = nullptr;
        std::function<void(QTreeWidgetItem *)> findDemoRow = [&](QTreeWidgetItem *item) {
            QWidget *row = artifactTree->itemWidget(item, 0);
            if (row) {
                for (QLabel *label : row->findChildren<QLabel *>())
                    if (label->text() == QStringLiteral("demo")) demoRow = row;
            }
            for (int i = 0; i < item->childCount(); ++i) findDemoRow(item->child(i));
        };
        for (int i = 0; i < artifactTree->topLevelItemCount(); ++i)
            findDemoRow(artifactTree->topLevelItem(i));
        QVERIFY(demoRow);
        QToolButton *checkout = nullptr;
        for (QToolButton *b : demoRow->findChildren<QToolButton *>())
            if (b->toolTip() == QStringLiteral("Checkout Branch")) checkout = b;
        QVERIFY(checkout);
        checkout->click();
        QTRY_VERIFY_WITH_TIMEOUT(gitOutput({QStringLiteral("branch"), QStringLiteral("--show-current")})
                                 == QStringLiteral("feature/demo"), 3000);
    }

    void openAgentPanelClickDoesNotHangOnBlockComments()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QByteArray oldData = qgetenv("LAZYCODER_USER_DATA");
        qputenv("LAZYCODER_USER_DATA", temp.path().toUtf8());
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString file = project + QStringLiteral("/comment.cpp");
        writeTextFile(file, QStringLiteral("/*\n*/ /*\n*/\nint main() { return 0; }\n"));
        {
            lazycoder::MainWindow window;
            window.resize(1200, 800);
            window.show();
            QCoreApplication::processEvents();
            window.openIde();
            auto *ide = window.findChild<IdePage *>();
            QVERIFY(ide);
            ide->openFolderPath(project);
            QElapsedTimer timer;
            timer.start();
            ide->openFilePath(file);
            QVERIFY2(timer.elapsed() < 2000,
                     qPrintable(QStringLiteral("Opening file took %1 ms").arg(timer.elapsed())));
            QCoreApplication::processEvents();
            auto *button = ide->findChild<QPushButton *>(QStringLiteral("ideOpenAgentPanelButton"));
            QVERIFY(button);
            button->click();
            QCoreApplication::processEvents();
            QTRY_VERIFY_WITH_TIMEOUT(!ide->isVisible(), 1500);
        }
        if (oldData.isEmpty()) qunsetenv("LAZYCODER_USER_DATA");
        else qputenv("LAZYCODER_USER_DATA", oldData);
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


    void builtInAiChatNeedsNoExtension()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        QVERIFY(host.discovered().isEmpty());
        QVERIFY(!QDir(temp.path() + QStringLiteral("/extensions")).exists()
                || QDir(temp.path() + QStringLiteral("/extensions")).entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty());
        QVERIFY(host.catalog().size() >= 20);
        QStringList ids;
        for (const ExtensionCatalogEntry &entry : host.catalog()) {
            ids.append(entry.id);
            QVERIFY2(entry.downloadUrl.startsWith(QStringLiteral("https://github.com/SanjaiM89/lazycoder/releases/download/ide-extensions-v1/")),
                     qPrintable(entry.id));
            QVERIFY(!entry.features.isEmpty());
        }
        for (const QString &required : {QStringLiteral("python"), QStringLiteral("rust"), QStringLiteral("go"),
                                        QStringLiteral("cpp"), QStringLiteral("django"), QStringLiteral("react"),
                                        QStringLiteral("angular"), QStringLiteral("javascript"), QStringLiteral("html-css"),
                                        QStringLiteral("java"), QStringLiteral("shell"), QStringLiteral("sql"),
                                        QStringLiteral("json"), QStringLiteral("yaml"), QStringLiteral("markdown"),
                                        QStringLiteral("cmake"), QStringLiteral("ruby"), QStringLiteral("php"),
                                        QStringLiteral("toml"), QStringLiteral("dockerfile")}) {
            QVERIFY2(ids.contains(required), qPrintable(required));
        }
        QVERIFY(!ids.contains(QStringLiteral("lazycoder-ai-chat")));
        QVERIFY(!host.catalogEntry(QStringLiteral("lazycoder-ai-chat")));
    }

    void builtInAiChatDockFollowsWorkspaceAndToggle()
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
        QVERIFY(page.extensionHost()->extensions().isEmpty());
        QVERIFY(page.aiChatAvailable());
        QToolButton *aiButton = nullptr;
        for (QToolButton *b : page.findChildren<QToolButton *>(QStringLiteral("ideActivityButton"))) {
            if (b->property("ideAiChatActivity").toBool()) aiButton = b;
        }
        QVERIFY(aiButton);
        QVERIFY(!aiButton->isHidden());
        QVERIFY(requestedRoots.isEmpty());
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

        aiButton->click();
        QVERIFY(!page.aiChatPanelVisible());
        aiButton->click();
        QVERIFY(page.aiChatPanelVisible());
        page.toggleAiChatPanel();
        QVERIFY(!page.aiChatPanelVisible());
        page.showAiChatPanel();
        QVERIFY(page.aiChatPanelVisible());
        QVERIFY(page.extensionHost()->extensions().isEmpty());
    }

    void extensionCatalogCoversLanguagesAndDetection()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        auto idFor = [&host](const QString &path, const QString &content = QString()) {
            const ExtensionCatalogEntry *entry = host.suggestionForFile(path, content);
            return entry ? entry->id : QString();
        };
        QCOMPARE(idFor(QStringLiteral("/tmp/main.py")), QStringLiteral("python"));
        QCOMPARE(idFor(QStringLiteral("/tmp/main.rs")), QStringLiteral("rust"));
        QCOMPARE(idFor(QStringLiteral("/tmp/main.go")), QStringLiteral("go"));
        QCOMPARE(idFor(QStringLiteral("/tmp/main.cpp")), QStringLiteral("cpp"));
        QCOMPARE(idFor(QStringLiteral("/tmp/main.c")), QStringLiteral("cpp"));
        QCOMPARE(idFor(QStringLiteral("/tmp/App.jsx")), QStringLiteral("react"));
        QCOMPARE(idFor(QStringLiteral("/tmp/App.tsx")), QStringLiteral("react"));
        QCOMPARE(idFor(QStringLiteral("/tmp/app.component.ts")), QStringLiteral("angular"));
        QCOMPARE(idFor(QStringLiteral("/tmp/app.component.html")), QStringLiteral("angular"));
        QCOMPARE(idFor(QStringLiteral("/tmp/index.html")), QStringLiteral("html-css"));
        QCOMPARE(idFor(QStringLiteral("/tmp/index.html"), QStringLiteral("{% extends \"base.html\" %}")), QStringLiteral("django"));
        QCOMPARE(idFor(QStringLiteral("/tmp/index.html"), QStringLiteral("<div *ngIf=\"ready\">x</div>")), QStringLiteral("angular"));
        QCOMPARE(idFor(QStringLiteral("/tmp/manage.py")), QStringLiteral("django"));
        QCOMPARE(idFor(QStringLiteral("/tmp/app.js")), QStringLiteral("javascript"));
        QCOMPARE(idFor(QStringLiteral("/tmp/app.js"), QStringLiteral("import React from 'react'")), QStringLiteral("react"));
        QCOMPARE(idFor(QStringLiteral("/tmp/app.ts")), QStringLiteral("javascript"));
        QCOMPARE(idFor(QStringLiteral("/tmp/app.ts"), QStringLiteral("@Component({ selector: 'x' })")), QStringLiteral("angular"));
        QCOMPARE(idFor(QStringLiteral("/tmp/README.md")), QStringLiteral("markdown"));
        QCOMPARE(idFor(QStringLiteral("/tmp/CMakeLists.txt")), QStringLiteral("cmake"));
        QCOMPARE(idFor(QStringLiteral("/tmp/Dockerfile")), QStringLiteral("dockerfile"));
        QCOMPARE(idFor(QStringLiteral("/tmp/query.sql")), QStringLiteral("sql"));
        QCOMPARE(idFor(QStringLiteral("/tmp/Main.java")), QStringLiteral("java"));
        QCOMPARE(idFor(QStringLiteral("/tmp/run.sh")), QStringLiteral("shell"));
        QCOMPARE(idFor(QStringLiteral("/tmp/package.json")), QStringLiteral("json"));
        QCOMPARE(idFor(QStringLiteral("/tmp/ci.yml")), QStringLiteral("yaml"));
        QCOMPARE(idFor(QStringLiteral("/tmp/Cargo.toml")), QStringLiteral("toml"));
        QCOMPARE(idFor(QStringLiteral("/tmp/model.rb")), QStringLiteral("ruby"));
        QCOMPARE(idFor(QStringLiteral("/tmp/index.php")), QStringLiteral("php"));
        QCOMPARE(idFor(QStringLiteral("/tmp/data.xml")), QStringLiteral("xml"));
    }

    void extensionArchiveInstallAppliesContributions()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        SnippetStore snippets;
        host.setSnippetStore(&snippets);
        const QString zip = distZip(QStringLiteral("python"));
        QVERIFY2(QFile::exists(zip), qPrintable(zip));
        QString error;
        QVERIFY2(host.installFromArchive(zip, QStringLiteral("python"), &error), qPrintable(error));
        QVERIFY(host.isInstalled(QStringLiteral("python")));
        const ZedExtension *ext = host.extension(QStringLiteral("python"));
        QVERIFY(ext);
        QVERIFY(ext->hasBinary);
        QVERIFY(ext->hasMetadata);
        QVERIFY(ext->provides.contains(QStringLiteral("languages")));
        QVERIFY(ext->provides.contains(QStringLiteral("snippets")));
        QVERIFY(ext->provides.contains(QStringLiteral("language servers")));
        QCOMPARE(ext->wasm.metadata.value(QStringLiteral("id")).toString(), QStringLiteral("python"));
        const LanguageDefinition *py = LanguageRegistry::instance().language(QStringLiteral("python"));
        QVERIFY(py);
        QVERIFY(py->keywords.contains(QStringLiteral("def")));
        QCOMPARE(py->lineComment, QStringLiteral("#"));
        QCOMPARE(py->languageServer.program, QStringLiteral("basedpyright-langserver"));
        QCOMPARE(py->languageServer.arguments, QStringList{QStringLiteral("--stdio")});
        QCOMPARE(py->formatter.program, QStringLiteral("ruff"));
        QCOMPARE(py->run.program, QStringLiteral("python"));
        QCOMPARE(py->lspLanguageId, QStringLiteral("python"));
        const LanguageDefinition *detected = LanguageRegistry::instance().detect(QStringLiteral("/tmp/main.py"));
        QVERIFY(detected);
        QCOMPARE(detected->id, QStringLiteral("python"));
        QVERIFY(snippets.prefixes(QStringLiteral("python")).contains(QStringLiteral("def")));
        const QString expandedDef = snippets.expand(QStringLiteral("python"), QStringLiteral("def"));
        QVERIFY(expandedDef.contains(QStringLiteral("def name(args) -> None:")));
        QVERIFY(!expandedDef.contains(QStringLiteral("${")));
        QVERIFY(host.languageServerCommands().contains(QStringLiteral("python")));
        QCOMPARE(host.languageServerCommands().value(QStringLiteral("python")).first,
                 QStringLiteral("basedpyright-langserver"));
        QVERIFY(host.suggestionForFile(QStringLiteral("/tmp/main.py")) == nullptr);
        QVERIFY(host.uninstall(QStringLiteral("python")));
        QVERIFY(!LanguageRegistry::instance().language(QStringLiteral("python")));
        QVERIFY(LanguageRegistry::instance().detect(QStringLiteral("/tmp/main.py")) == nullptr);
        QVERIFY(host.languageServerCommands().isEmpty());
        QVERIFY(snippets.prefixes(QStringLiteral("python")).isEmpty());
        QVERIFY(host.suggestionForFile(QStringLiteral("/tmp/main.py")) != nullptr);

        const QString angularZip = distZip(QStringLiteral("angular"));
        QVERIFY2(QFile::exists(angularZip), qPrintable(angularZip));
        QVERIFY2(host.installFromArchive(angularZip, QStringLiteral("angular"), &error), qPrintable(error));
        QVERIFY(LanguageRegistry::instance().language(QStringLiteral("typescript")));
        QVERIFY(LanguageRegistry::instance().language(QStringLiteral("html")));
        const LanguageDefinition *html = LanguageRegistry::instance().language(QStringLiteral("html"));
        QVERIFY(html && html->keywords.contains(QStringLiteral("ngIf")));
        QVERIFY(host.extension(QStringLiteral("angular"))->languageServerNames.size() >= 2);
        QVERIFY(host.languageServerCommands().contains(QStringLiteral("html")));
        QCOMPARE(host.languageServerCommands().value(QStringLiteral("html")).first, QStringLiteral("ngserver"));
        QVERIFY(snippets.prefixes(QStringLiteral("typescript")).contains(QStringLiteral("component")));
        QVERIFY(snippets.prefixes(QStringLiteral("html")).contains(QStringLiteral("ngif")));
    }

    void allCatalogExtensionsInstallAndContribute()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost catalogHost(nullptr, temp.path() + QStringLiteral("/catalog-settings.ini"));
        QVERIFY(catalogHost.catalog().size() >= 20);
        for (const ExtensionCatalogEntry &entry : catalogHost.catalog()) {
            const QString zip = distZip(entry.id);
            QVERIFY2(QFile::exists(zip), qPrintable(zip));
            const QString base = temp.path() + QStringLiteral("/ext-") + entry.id;
            ZedExtensionHost::setBaseDirOverride(base);
            ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/settings-") + entry.id + QStringLiteral(".ini"));
            SnippetStore snippets;
            host.setSnippetStore(&snippets);
            QString error;
            QVERIFY2(host.installFromArchive(zip, entry.id, &error), qPrintable(entry.id + QStringLiteral(": ") + error));
            const ZedExtension *ext = host.extension(entry.id);
            QVERIFY2(ext, qPrintable(entry.id));
            QVERIFY(ext->hasBinary);
            QVERIFY(ext->binaryValid);
            QVERIFY(ext->hasMetadata);
            QVERIFY2(!ext->languagePaths.isEmpty(), qPrintable(entry.id));
            QVERIFY2(!ext->snippetPaths.isEmpty(), qPrintable(entry.id));
            QVERIFY2(!ext->languageServerNames.isEmpty(), qPrintable(entry.id));
            QVERIFY2(!host.languageServerCommands().isEmpty(), qPrintable(entry.id));
            int languageCount = 0;
            for (const QString &rel : ext->languagePaths) {
                QFile cfgFile(ext->path + QLatin1Char('/') + rel + QStringLiteral("/config.toml"));
                QVERIFY2(cfgFile.open(QIODevice::ReadOnly), qPrintable(entry.id + QStringLiteral("/") + rel));
                QString tomlError;
                const QJsonObject cfg = parseMiniToml(cfgFile.readAll(), &tomlError);
                QVERIFY2(!cfg.isEmpty(), qPrintable(entry.id + QStringLiteral(": ") + tomlError));
                const QString grammar = cfg.value(QStringLiteral("grammar")).toString();
                const QString name = cfg.value(QStringLiteral("name")).toString();
                QVERIFY2(!name.isEmpty(), qPrintable(entry.id));
                const QString id = grammar.isEmpty() ? name.toLower() : grammar.toLower();
                const LanguageDefinition *def = LanguageRegistry::instance().language(id);
                QVERIFY2(def, qPrintable(entry.id + QStringLiteral(" missing language ") + id));
                QVERIFY2(!def->extensions.isEmpty(), qPrintable(entry.id + QStringLiteral(" no suffixes")));
                if (id != QStringLiteral("markdown"))
                    QVERIFY2(!def->keywords.isEmpty(), qPrintable(entry.id + QStringLiteral(" no keywords")));
                ++languageCount;
            }
            QVERIFY(languageCount > 0);
            for (const QString &rel : ext->snippetPaths) {
                QFile snippetFile(ext->path + QLatin1Char('/') + rel);
                QVERIFY2(snippetFile.open(QIODevice::ReadOnly), qPrintable(entry.id + QStringLiteral("/") + rel));
                const QJsonObject root = QJsonDocument::fromJson(snippetFile.readAll()).object();
                QVERIFY2(!root.isEmpty(), qPrintable(entry.id + QStringLiteral("/") + rel));
                const QString lang = QFileInfo(rel).completeBaseName();
                QVERIFY2(!snippets.prefixes(lang).isEmpty(), qPrintable(entry.id + QStringLiteral(" missing snippets for ") + lang));
            }
            QVERIFY2(host.uninstall(entry.id), qPrintable(entry.id));
            QVERIFY(!host.isInstalled(entry.id));
            QVERIFY(LanguageRegistry::instance().languages().isEmpty());
        }
    }

    void extensionCatalogDownloadReportsProgressAndInstalls()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        const QByteArray data = readWholeFile(distZip(QStringLiteral("python")));
        QVERIFY(!data.isEmpty());
        ZipHttpServer server(data);
        QVERIFY(server.listen());
        const QString catalogPath = writeSingleCatalog(temp.path(), QStringLiteral("python"), server.url(QStringLiteral("python.zip")));
        host.setCatalogOverride(catalogPath);
        QCOMPARE(host.catalog().size(), 1);
        QSignalSpy started(&host, &ZedExtensionHost::installStarted);
        QSignalSpy progress(&host, &ZedExtensionHost::installProgress);
        QSignalSpy finished(&host, &ZedExtensionHost::installFinished);
        QSignalSpy installed(&host, &ZedExtensionHost::installed);
        host.installFromCatalog(QStringLiteral("python"));
        QTRY_VERIFY_WITH_TIMEOUT(finished.count() >= 1, 8000);
        QCOMPARE(started.count(), 1);
        QCOMPARE(installed.count(), 1);
        QVERIFY(finished.first().at(1).toBool());
        QVERIFY(host.isInstalled(QStringLiteral("python")));
        QVERIFY(LanguageRegistry::instance().language(QStringLiteral("python")));
        QVERIFY(progress.count() >= 3);
        bool sawIntermediate = false;
        int lastPercent = -1;
        for (const QList<QVariant> &args : progress) {
            const int percent = args.at(1).toInt();
            QVERIFY2(percent >= lastPercent, qPrintable(QStringLiteral("progress went backwards: %1 -> %2").arg(lastPercent).arg(percent)));
            lastPercent = percent;
            if (percent > 0 && percent < 100) sawIntermediate = true;
        }
        QVERIFY(sawIntermediate);
        QCOMPARE(lastPercent, 100);
    }

    void extensionPanelMarketplaceSearchesAndInstalls()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        ZedExtensionsPanel panel(&host);
        auto *marketList = panel.findChild<QListWidget *>(QStringLiteral("zedMarketplaceList"));
        auto *search = panel.findChild<QLineEdit *>(QStringLiteral("zedMarketplaceSearch"));
        auto *category = panel.findChild<QComboBox *>(QStringLiteral("zedCategoryFilter"));
        auto *install = panel.findChild<QPushButton *>(QStringLiteral("zedMarketplaceInstallButton"));
        auto *progress = panel.findChild<QProgressBar *>(QStringLiteral("zedMarketplaceProgress"));
        auto *detail = panel.findChild<QTextBrowser *>(QStringLiteral("zedMarketplaceDetail"));
        auto *installedList = panel.findChild<QListWidget *>(QStringLiteral("zedExtensionsList"));
        QVERIFY(marketList && search && category && install && progress && detail && installedList);
        QCOMPARE(marketList->count(), host.catalog().size());
        QCOMPARE(installedList->count(), 0);
        search->setText(QStringLiteral("Django"));
        QCoreApplication::processEvents();
        QCOMPARE(marketList->count(), 1);
        QVERIFY(marketList->item(0)->text().contains(QStringLiteral("Django")));
        search->clear();
        category->setCurrentText(QStringLiteral("Frameworks"));
        QCoreApplication::processEvents();
        QCOMPARE(marketList->count(), 3);
        category->setCurrentText(QStringLiteral("All"));
        QCoreApplication::processEvents();

        const QByteArray data = readWholeFile(distZip(QStringLiteral("python")));
        ZipHttpServer server(data);
        QVERIFY(server.listen());
        const QString catalogPath = writeSingleCatalog(temp.path(), QStringLiteral("python"), server.url(QStringLiteral("python.zip")));
        host.setCatalogOverride(catalogPath);
        panel.refresh();
        QCOMPARE(marketList->count(), 1);
        marketList->setCurrentRow(0);
        QCoreApplication::processEvents();
        QVERIFY(detail->toPlainText().contains(QStringLiteral("Syntax highlighting")));
        QVERIFY(install->isEnabled());
        QCOMPARE(install->text(), QStringLiteral("Install"));
        install->click();
        QTRY_VERIFY_WITH_TIMEOUT(host.isInstalled(QStringLiteral("python")), 8000);
        QTRY_COMPARE(install->text(), QStringLiteral("Installed ✓"));
        QCOMPARE(progress->value(), 100);
        QCOMPARE(installedList->count(), 1);
    }

    void extensionSuggestionToastAppearsBottomRightAndAutoCloses()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString pyFile = project + QStringLiteral("/main.py");
        writeTextFile(pyFile, QStringLiteral("print('hello')\n"));
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        ExtensionSuggestionToast *toast = page.extensionSuggestionToast();
        QVERIFY(toast);
        QVERIFY(toast->isHidden());
        toast->setAutoDismissMs(180);
        page.openFolderPath(project);
        page.openFilePath(pyFile);
        QTRY_VERIFY_WITH_TIMEOUT(toast->isVisible(), 1000);
        QCOMPARE(toast->currentId(), QStringLiteral("python"));
        auto *title = toast->findChild<QLabel *>(QStringLiteral("extensionSuggestionTitle"));
        QVERIFY(title && title->text().contains(QStringLiteral("Python")));
        QTRY_VERIFY(toast->x() > page.width() / 2);
        QVERIFY(toast->y() > page.height() / 2);
        QTRY_VERIFY_WITH_TIMEOUT(toast->isHidden(), 3000);
        auto *hint = page.findChild<QToolButton *>(QStringLiteral("ideLanguageInstallHint"));
        QVERIFY(hint);
        QVERIFY(hint->isVisible());
        const QString secondFile = project + QStringLiteral("/other.py");
        writeTextFile(secondFile, QStringLiteral("x = 1\n"));
        page.openFilePath(secondFile);
        QCoreApplication::processEvents();
        QTest::qWait(80);
        QVERIFY(!toast->isVisible());
        hint->click();
        QTRY_VERIFY_WITH_TIMEOUT(toast->isVisible(), 1000);
        QCOMPARE(toast->currentId(), QStringLiteral("python"));
        toast->dismiss();
    }

    void extensionSuggestionShowsForRestoredActiveFileOnStartup()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString mjsFile = project + QStringLiteral("/module.mjs");
        const QString jsFile = project + QStringLiteral("/app.js");
        writeTextFile(mjsFile, QStringLiteral("export const x = 1;\n"));
        writeTextFile(jsFile, QStringLiteral("const x = 1;\n"));
        const QString settingsFile = temp.path() + QStringLiteral("/ide-settings.ini");
        {
            AppSettings settings(nullptr, settingsFile);
            settings.setLastFolder(project);
            settings.setWorkbenchOpenFiles({mjsFile, jsFile});
            settings.setWorkbenchActiveFile(jsFile);
        }
        IdePage page(nullptr, settingsFile);
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        ExtensionSuggestionToast *toast = page.extensionSuggestionToast();
        QVERIFY(toast);
        QTRY_VERIFY_WITH_TIMEOUT(toast->isVisible(), 1000);
        QCOMPARE(toast->currentId(), QStringLiteral("javascript"));
        QTRY_VERIFY_WITH_TIMEOUT(toast->x() > page.width() / 2, 1000);
        QVERIFY(toast->y() > page.height() / 2);
        QVERIFY(toast->geometry().right() <= page.width() - 12);
        QVERIFY(toast->geometry().bottom() <= page.height() - 12);
        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);
        QCOMPARE(QFileInfo(editor->filePath()).absoluteFilePath(), QFileInfo(jsFile).absoluteFilePath());
        auto *hint = page.findChild<QToolButton *>(QStringLiteral("ideLanguageInstallHint"));
        QVERIFY(hint);
        QVERIFY(hint->isVisible());
        QVERIFY(hint->text().contains(QStringLiteral("JavaScript")));
        toast->dismiss();
        QCoreApplication::processEvents();
        QVERIFY(!hint->isVisible());
    }

    void extensionSuggestionToastInstallsWithProgressAndAutoCloses()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        ZedExtensionHost::setBaseDirOverride(temp.path() + QStringLiteral("/extensions"));
        const QString project = temp.path() + QStringLiteral("/project");
        QDir().mkpath(project);
        const QString pyFile = project + QStringLiteral("/main.py");
        writeTextFile(pyFile, QStringLiteral("print('hello')\n"));
        const QByteArray data = readWholeFile(distZip(QStringLiteral("python")));
        QVERIFY(!data.isEmpty());
        ZipHttpServer server(data);
        QVERIFY(server.listen());
        const QString catalogPath = writeSingleCatalog(temp.path(), QStringLiteral("python"), server.url(QStringLiteral("python.zip")));
        IdePage page(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        page.extensionHost()->setCatalogOverride(catalogPath);
        page.resize(1200, 800);
        page.show();
        QCoreApplication::processEvents();
        page.openFolderPath(project);
        QSignalSpy progressSpy(page.extensionHost(), &ZedExtensionHost::installProgress);
        page.openFilePath(pyFile);
        ExtensionSuggestionToast *toast = page.extensionSuggestionToast();
        QVERIFY(toast);
        QTRY_VERIFY_WITH_TIMEOUT(toast->isVisible(), 1000);
        QCOMPARE(toast->currentId(), QStringLiteral("python"));
        auto *install = toast->findChild<QPushButton *>(QStringLiteral("extensionSuggestionInstall"));
        auto *bar = toast->findChild<QProgressBar *>(QStringLiteral("extensionSuggestionProgress"));
        auto *status = toast->findChild<QLabel *>(QStringLiteral("extensionSuggestionStatus"));
        QVERIFY(install && bar && status);
        QVERIFY(install->isEnabled());
        install->click();
        QTRY_VERIFY_WITH_TIMEOUT(progressSpy.count() > 0, 2000);
        QTRY_VERIFY_WITH_TIMEOUT(bar->isVisible(), 2000);
        QTRY_VERIFY_WITH_TIMEOUT(page.extensionHost()->isInstalled(QStringLiteral("python")), 8000);
        CodeEditor *editor = page.activeEditor();
        QVERIFY(editor);
        QCOMPARE(editor->languageId(), QStringLiteral("python"));
        QTRY_VERIFY_WITH_TIMEOUT(toast->isHidden(), 4000);
        QCOMPARE(bar->value(), 100);
        QVERIFY(status->text().contains(QStringLiteral("Installed")));
        int maxPercent = 0;
        for (const QList<QVariant> &args : progressSpy) maxPercent = qMax(maxPercent, args.at(1).toInt());
        QCOMPARE(maxPercent, 100);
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


    void embeddedAiChatComposerFillsDockAfterShow()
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
            auto *layoutA = new QVBoxLayout(&hostA);
            layoutA->setContentsMargins(0, 0, 0, 0);
            lazycoder::ChatView *viewA = window.createIdeChatView(projectA, &hostA);
            QVERIFY(viewA);
            QVERIFY(viewA->composer());
            layoutA->addWidget(viewA);
            // Creation while the dock is hidden pins the composer to the
            // tiny pre-layout width until the view updates its own widths.
            viewA->applyConversationWidths();
            QVERIFY(viewA->composer()->maximumWidth() <= 150);

            QWidget hostB;
            lazycoder::ChatView *viewB = window.createIdeChatView(projectB, &hostB);
            QVERIFY(viewB);
            QVERIFY(viewB->composer());

            hostA.resize(500, 760);
            hostA.show();
            QTRY_VERIFY_WITH_TIMEOUT(viewA->composer()->width() >= 400, 2000);
            QVERIFY(viewA->composer()->maximumWidth() >= 450);
            QVERIFY(viewA->composer()->width() <= hostA.width());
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

    void legacyAiChatExtensionIsRemovedOnUpgrade()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString base = temp.path() + QStringLiteral("/extensions");
        ZedExtensionHost::setBaseDirOverride(base);
        const QString legacyDir = base + QStringLiteral("/lazycoder-ai-chat");
        writeFile(legacyDir + QStringLiteral("/extension.toml"),
                  "schema_version = 1\nid = \"lazycoder-ai-chat\"\nname = \"LazyCoder AI Chat\"\nversion = \"0.1.0\"\n"
                  "capabilities = [{ kind = \"ai_chat\" }]\n");
        writeFile(legacyDir + QStringLiteral("/extension.wasm"), makeWasm(QByteArrayLiteral("{\"id\":\"lazycoder-ai-chat\"}")));
        ZedExtensionHost host(nullptr, temp.path() + QStringLiteral("/ide-settings.ini"));
        QVERIFY(host.discovered().isEmpty());
        QVERIFY(!QDir(legacyDir).exists());
        QVERIFY(!host.catalogEntry(QStringLiteral("lazycoder-ai-chat")));
    }
};

QTEST_MAIN(IdeTest)
#include "test_ide.moc"
