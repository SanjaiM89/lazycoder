#include "ide/ext/ZedExtensionHost.h"
#include "ide/ext/MiniToml.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/ui/Snippets.h"
#include "ide/ui/ThemeRegistry.h"

#include "core/paths.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSettings>

namespace {

QString g_baseOverride;

QString slugify(const QString &text)
{
    QString out;
    for (const QChar c : text.toLower()) {
        if (c.isLetterOrNumber()) out += c;
        else if (!out.isEmpty() && !out.endsWith(QLatin1Char('-'))) out += QLatin1Char('-');
    }
    while (out.endsWith(QLatin1Char('-'))) out.chop(1);
    return out;
}

QStringList stringList(const QJsonValue &v)
{
    QStringList out;
    if (v.isString()) {
        if (!v.toString().trimmed().isEmpty()) out.append(v.toString().trimmed());
    } else if (v.isArray()) {
        for (const QJsonValue &item : v.toArray()) {
            const QString s = item.toString().trimmed();
            if (!s.isEmpty()) out.append(s);
        }
    }
    return out;
}

bool copyDirRecursive(const QString &src, const QString &dst)
{
    QDir source(src);
    if (!source.exists()) return false;
    if (!QDir().mkpath(dst)) return false;
    const QFileInfoList entries = source.entryInfoList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden);
    for (const QFileInfo &entry : entries) {
        const QString target = dst + QLatin1Char('/') + entry.fileName();
        if (entry.isDir()) {
            if (!copyDirRecursive(entry.absoluteFilePath(), target)) return false;
        } else {
            QFile::remove(target);
            if (!QFile::copy(entry.absoluteFilePath(), target)) return false;
        }
    }
    return true;
}

bool copyFile(const QString &src, const QString &dst)
{
    QFile::remove(dst);
    return QFile::copy(src, dst);
}

QColor zedColor(const QJsonObject &o, const QString &key)
{
    const QString value = o.value(key).toString();
    if (value.isEmpty()) return {};
    QColor c(value);
    if (!c.isValid()) {
        // Zed themes use 0xRRGGBBAA or #RRGGBBAA hex strings occasionally.
        if (value.startsWith(QStringLiteral("0x")) && value.size() == 10) {
            bool ok = false;
            const uint rgba = value.mid(2).toUInt(&ok, 16);
            if (ok) c = QColor(int((rgba >> 24) & 0xff), int((rgba >> 16) & 0xff), int((rgba >> 8) & 0xff), int(rgba & 0xff));
        }
    }
    return c;
}

void applyZedThemeFile(const QString &path, const QString &extId)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonArray themes = root.value(QStringLiteral("themes")).toArray();
    for (const QJsonValue &tv : themes) {
        const QJsonObject t = tv.toObject();
        const QString name = t.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;
        ThemeDefinition def;
        def.id = QStringLiteral("ext:") + extId + QStringLiteral(":") + slugify(name);
        def.name = name;
        def.family = root.value(QStringLiteral("name")).toString(extId);
        def.type = t.value(QStringLiteral("appearance")).toString() == QStringLiteral("light")
            ? ThemeType::Light : ThemeType::Dark;
        def.order = 100;
        const QJsonObject style = t.value(QStringLiteral("style")).toObject();
        auto put = [&def](const QString &key, const QColor &c) { if (c.isValid()) def.colors.insert(key, c); };
        const QColor bg = zedColor(style, QStringLiteral("background"));
        const QColor fg = zedColor(style, QStringLiteral("foreground"));
        const QColor accent = zedColor(style, QStringLiteral("accent"));
        const QColor border = zedColor(style, QStringLiteral("border"));
        put(ThemeKeys::windowBackground, bg);
        put(ThemeKeys::windowForeground, fg);
        put(ThemeKeys::text, fg);
        put(ThemeKeys::editorBackground, bg);
        put(ThemeKeys::editorForeground, fg);
        put(ThemeKeys::sidebarBackground, zedColor(style, QStringLiteral("element.background")));
        put(ThemeKeys::accent, accent);
        put(ThemeKeys::border, border);
        put(ThemeKeys::divider, border);
        const QJsonObject syntax = style.value(QStringLiteral("syntax")).toObject();
        auto syn = [&](const QString &zedKey, const QString &ourKey) {
            const QJsonObject s = syntax.value(zedKey).toObject();
            put(ourKey, zedColor(s, QStringLiteral("color")));
        };
        syn(QStringLiteral("comment"), ThemeKeys::comment);
        syn(QStringLiteral("keyword"), ThemeKeys::keyword);
        syn(QStringLiteral("string"), ThemeKeys::string);
        syn(QStringLiteral("number"), ThemeKeys::number);
        syn(QStringLiteral("function"), ThemeKeys::function);
        syn(QStringLiteral("type"), ThemeKeys::type);
        syn(QStringLiteral("variable"), ThemeKeys::variable);
        syn(QStringLiteral("constant"), ThemeKeys::constant);
        if (def.valid()) ThemeRegistry::instance().registerUserTheme(def);
    }
}

} // namespace

ZedExtensionHost::ZedExtensionHost(QObject *parent, const QString &settingsFile)
    : QObject(parent), m_settingsFile(settingsFile)
{
    if (g_baseOverride.isEmpty()) seedBundledExtensions();
    scan();
}

QString ZedExtensionHost::baseDir()
{
    if (!g_baseOverride.isEmpty()) return g_baseOverride;
    return lazycoder::paths::userDataDir() + QStringLiteral("/ide-extensions");
}

QString ZedExtensionHost::extensionsDir()
{
    QDir().mkpath(baseDir());
    return baseDir();
}

void ZedExtensionHost::setBaseDirOverride(const QString &dir)
{
    g_baseOverride = dir;
}

QString ZedExtensionHost::makeSettingsFile() const
{
    return m_settingsFile.isEmpty()
        ? lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini")
        : m_settingsFile;
}

QStringList ZedExtensionHost::disabledIds() const
{
    QSettings s(makeSettingsFile(), QSettings::IniFormat);
    return s.value(QStringLiteral("extensions/disabled")).toStringList();
}

void ZedExtensionHost::setDisabledIds(const QStringList &ids)
{
    QSettings s(makeSettingsFile(), QSettings::IniFormat);
    s.setValue(QStringLiteral("extensions/disabled"), ids);
}

QString ZedExtensionHost::extensionPath(const QString &id) const
{
    for (const ZedExtension &e : m_extensions)
        if (e.id == id) return e.path;
    const QString guess = baseDir() + QLatin1Char('/') + id;
    return QFileInfo(guess).isDir() ? guess : QString();
}

QStringList ZedExtensionHost::discovered() const
{
    QStringList out;
    for (const ZedExtension &e : m_extensions) out.append(e.id);
    return out;
}

bool ZedExtensionHost::isEnabled(const QString &id) const
{
    return !disabledIds().contains(id);
}

void ZedExtensionHost::setEnabled(const QString &id, bool enabled)
{
    QStringList disabled = disabledIds();
    if (enabled) {
        if (!disabled.removeAll(id)) return;
    } else if (!disabled.contains(id)) {
        disabled.append(id);
    } else {
        return;
    }
    setDisabledIds(disabled);
    scan();
    applyContributions();
}

bool ZedExtensionHost::parseExtensionDir(const QString &dir, ZedExtension *out, QString *error) const
{
    const QString manifestPath = dir + QStringLiteral("/extension.toml");
    QFile manifestFile(manifestPath);
    if (!manifestFile.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("missing extension.toml");
        return false;
    }
    QString tomlError;
    const QJsonObject manifest = parseMiniToml(manifestFile.readAll(), &tomlError);
    if (manifest.isEmpty()) {
        if (error) *error = QStringLiteral("invalid extension.toml: %1").arg(tomlError);
        return false;
    }
    const QString id = manifest.value(QStringLiteral("id")).toString().trimmed();
    const QString name = manifest.value(QStringLiteral("name")).toString().trimmed();
    const QString version = manifest.value(QStringLiteral("version")).toString().trimmed();
    if (id.isEmpty() || name.isEmpty() || version.isEmpty()) {
        if (error) *error = QStringLiteral("extension.toml requires id, name and version");
        return false;
    }
    if (!manifest.contains(QStringLiteral("schema_version"))) {
        if (error) *error = QStringLiteral("extension.toml requires schema_version");
        return false;
    }

    QString wasmPath = dir + QStringLiteral("/extension.wasm");
    const QJsonObject lib = manifest.value(QStringLiteral("lib")).toObject();
    const QString libPath = lib.value(QStringLiteral("path")).toString();
    if (!libPath.isEmpty()) wasmPath = QDir(dir).absoluteFilePath(libPath);
    if (!QFileInfo::exists(wasmPath)) {
        if (error) *error = QStringLiteral("binary extension missing extension.wasm (VS Code/VSIX packages are not supported)");
        return false;
    }
    const WasmInfo wasm = inspectWasmFile(wasmPath);
    if (!wasm.valid) {
        if (error) *error = QStringLiteral("invalid extension.wasm: %1").arg(wasm.error);
        return false;
    }

    ZedExtension ext;
    ext.id = id;
    ext.name = name;
    ext.version = version;
    ext.description = manifest.value(QStringLiteral("description")).toString();
    ext.repository = manifest.value(QStringLiteral("repository")).toString();
    ext.authors = stringList(manifest.value(QStringLiteral("authors")));
    ext.path = dir;
    ext.wasmPath = wasmPath;
    ext.enabled = isEnabled(id);
    ext.hasBinary = true;
    ext.binaryValid = true;
    ext.component = wasm.component;
    ext.hasMetadata = wasm.hasMetadata;
    ext.manifest = manifest;
    ext.wasm = wasm;
    ext.languagePaths = stringList(manifest.value(QStringLiteral("languages")));
    ext.themePaths = stringList(manifest.value(QStringLiteral("themes")));
    ext.snippetPaths = stringList(manifest.value(QStringLiteral("snippets")));
    const QJsonObject grammars = manifest.value(QStringLiteral("grammars")).toObject();
    for (auto it = grammars.constBegin(); it != grammars.constEnd(); ++it) ext.grammarNames.append(it.key());
    const QJsonObject servers = manifest.value(QStringLiteral("language_servers")).toObject();
    for (auto it = servers.constBegin(); it != servers.constEnd(); ++it) ext.languageServerNames.append(it.key());
    const QJsonObject debuggers = manifest.value(QStringLiteral("debug_adapters")).toObject();
    for (auto it = debuggers.constBegin(); it != debuggers.constEnd(); ++it) ext.debugAdapterNames.append(it.key());
    auto collectCapability = [&ext](const QJsonObject &cap) {
        const QString kind = cap.value(QStringLiteral("kind")).toString().trimmed();
        if (kind.isEmpty()) return;
        if (!ext.capabilityKinds.contains(kind)) ext.capabilityKinds.append(kind);
        if (kind.compare(QStringLiteral("ai_chat"), Qt::CaseInsensitive) == 0) {
            ext.hasAiChat = true;
            ext.aiChat = cap;
        }
    };
    for (const QJsonValue &cv : manifest.value(QStringLiteral("capabilities")).toArray())
        collectCapability(cv.toObject());
    const QJsonValue manifestAiChat = manifest.value(QStringLiteral("ai_chat"));
    if (manifestAiChat.isBool() && manifestAiChat.toBool()) {
        ext.hasAiChat = true;
        if (ext.aiChat.isEmpty()) ext.aiChat = QJsonObject{{QStringLiteral("kind"), QStringLiteral("ai_chat")}};
    } else if (manifestAiChat.isObject()) {
        QJsonObject cap = manifestAiChat.toObject();
        cap.insert(QStringLiteral("kind"), QStringLiteral("ai_chat"));
        ext.hasAiChat = true;
        ext.aiChat = cap;
        if (!ext.capabilityKinds.contains(QStringLiteral("ai_chat")))
            ext.capabilityKinds.append(QStringLiteral("ai_chat"));
    }
    const QJsonArray metaCaps = wasm.metadata.value(QStringLiteral("capabilities")).toArray();
    for (const QJsonValue &cv : metaCaps) {
        const QJsonObject cap = cv.toObject();
        if (cap.value(QStringLiteral("kind")).toString().compare(QStringLiteral("ai_chat"), Qt::CaseInsensitive) == 0) {
            ext.hasAiChat = true;
            if (ext.aiChat.isEmpty()) ext.aiChat = cap;
        }
        collectCapability(cap);
    }
    const QJsonObject metaContributes = wasm.metadata.value(QStringLiteral("contributes")).toObject();
    if (metaContributes.contains(QStringLiteral("ai_chat")) && !ext.hasAiChat) {
        QJsonObject cap = metaContributes.value(QStringLiteral("ai_chat")).toObject();
        cap.insert(QStringLiteral("kind"), QStringLiteral("ai_chat"));
        ext.hasAiChat = true;
        ext.aiChat = cap;
        if (!ext.capabilityKinds.contains(QStringLiteral("ai_chat")))
            ext.capabilityKinds.append(QStringLiteral("ai_chat"));
    }
    if (!ext.languagePaths.isEmpty()) ext.provides.append(QStringLiteral("languages"));
    if (!ext.grammarNames.isEmpty()) ext.provides.append(QStringLiteral("grammars"));
    if (!ext.themePaths.isEmpty()) ext.provides.append(QStringLiteral("themes"));
    if (!ext.snippetPaths.isEmpty()) ext.provides.append(QStringLiteral("snippets"));
    if (!ext.languageServerNames.isEmpty()) ext.provides.append(QStringLiteral("language servers"));
    if (!ext.debugAdapterNames.isEmpty()) ext.provides.append(QStringLiteral("debug adapters"));
    if (!stringList(manifest.value(QStringLiteral("icon_themes"))).isEmpty()) ext.provides.append(QStringLiteral("icon themes"));
    if (ext.hasAiChat) ext.provides.append(QStringLiteral("AI chat"));
    if (ext.provides.isEmpty()) ext.provides.append(QStringLiteral("binary"));
    if (out) *out = ext;
    return true;
}

void ZedExtensionHost::seedBundledExtensions()
{
    QSettings s(makeSettingsFile(), QSettings::IniFormat);
    if (s.value(QStringLiteral("extensions/bundledSeeded"), false).toBool()) return;
    const QString id = QStringLiteral("lazycoder-ai-chat");
    const QString target = baseDir() + QLatin1Char('/') + id;
    if (!QDir(target).exists()) {
        QString error;
        if (!installBundled(id, &error)) return;
    }
    s.setValue(QStringLiteral("extensions/bundledSeeded"), true);
}

bool ZedExtensionHost::installBundled(const QString &id, QString *error)
{
    const QString resourceDir = QStringLiteral(":/extensions/") + id;
    QFile manifestSrc(resourceDir + QStringLiteral("/extension.toml"));
    QFile wasmSrc(resourceDir + QStringLiteral("/extension.wasm"));
    if (!manifestSrc.exists() || !wasmSrc.exists()) {
        if (error) *error = QStringLiteral("bundled extension %1 is not embedded").arg(id);
        return false;
    }
    const QString target = extensionsDir() + QLatin1Char('/') + id;
    QDir(target).removeRecursively();
    if (!QDir().mkpath(target)) {
        if (error) *error = QStringLiteral("cannot create bundled extension directory");
        return false;
    }
    auto copyResource = [&target](QFile &src, const QString &name) -> bool {
        if (!src.open(QIODevice::ReadOnly)) return false;
        QFile out(target + QLatin1Char('/') + name);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
        return out.write(src.readAll()) >= 0;
    };
    if (!copyResource(manifestSrc, QStringLiteral("extension.toml"))
        || !copyResource(wasmSrc, QStringLiteral("extension.wasm"))) {
        if (error) *error = QStringLiteral("cannot extract bundled extension files");
        return false;
    }
    scan();
    applyContributions();
    emit installed(id);
    return true;
}

bool ZedExtensionHost::hasEnabledAiChat(QJsonObject *config) const
{
    for (const ZedExtension &ext : m_extensions) {
        if (!ext.enabled || !ext.hasAiChat) continue;
        if (config) *config = ext.aiChat;
        return true;
    }
    return false;
}

void ZedExtensionHost::scan()
{
    m_extensions.clear();
    m_errors.clear();
    const QString base = baseDir();
    const QStringList dirs = QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &d : dirs) {
        const QString path = base + QLatin1Char('/') + d;
        if (QFileInfo::exists(path + QStringLiteral("/package.json"))
            || !QDir(path).entryList({QStringLiteral("*.vsix")}, QDir::Files).isEmpty()) {
            m_errors.append(QStringLiteral("%1: VS Code/VSIX extension format is not supported; use Zed extension.toml + extension.wasm").arg(d));
            continue;
        }
        if (!QFileInfo::exists(path + QStringLiteral("/extension.toml"))) continue;
        ZedExtension ext;
        QString error;
        if (!parseExtensionDir(path, &ext, &error)) {
            m_errors.append(QStringLiteral("%1: %2").arg(d, error));
            continue;
        }
        m_extensions.append(ext);
    }
    emit scanned(discovered());
}

bool ZedExtensionHost::installFromDirectory(const QString &dir, QString *error)
{
    ZedExtension ext;
    if (!parseExtensionDir(dir, &ext, error)) return false;
    const QString target = extensionsDir() + QLatin1Char('/') + ext.id;
    if (QDir(target).exists() && !QDir(target).removeRecursively()) {
        if (error) *error = QStringLiteral("cannot replace existing extension directory");
        return false;
    }
    if (!copyDirRecursive(dir, target)) {
        if (error) *error = QStringLiteral("cannot copy extension into %1").arg(extensionsDir());
        return false;
    }
    scan();
    applyContributions();
    emit installed(ext.id);
    return true;
}

bool ZedExtensionHost::installFromWasm(const QString &wasmPath, const QString &manifestPath, QString *error)
{
    QFile mf(manifestPath);
    if (!mf.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot read manifest");
        return false;
    }
    QString tomlError;
    const QJsonObject manifest = parseMiniToml(mf.readAll(), &tomlError);
    const QString id = manifest.value(QStringLiteral("id")).toString().trimmed();
    if (id.isEmpty()) {
        if (error) *error = QStringLiteral("manifest has no id");
        return false;
    }
    const WasmInfo wasm = inspectWasmFile(wasmPath);
    if (!wasm.valid) {
        if (error) *error = QStringLiteral("invalid extension.wasm: %1").arg(wasm.error);
        return false;
    }
    const QString target = extensionsDir() + QLatin1Char('/') + id;
    QDir(target).removeRecursively();
    if (!QDir().mkpath(target)) {
        if (error) *error = QStringLiteral("cannot create extension directory");
        return false;
    }
    const QString manifestDest = target + QStringLiteral("/extension.toml");
    if (!copyFile(manifestPath, manifestDest) || !copyFile(wasmPath, target + QStringLiteral("/extension.wasm"))) {
        if (error) *error = QStringLiteral("cannot copy extension files");
        return false;
    }
    scan();
    applyContributions();
    emit installed(id);
    return true;
}

bool ZedExtensionHost::uninstall(const QString &id)
{
    for (const ZedExtension &e : m_extensions) {
        if (e.id != id) continue;
        const bool ok = QDir(e.path).removeRecursively();
        QStringList disabled = disabledIds();
        if (disabled.removeAll(id)) setDisabledIds(disabled);
        scan();
        applyContributions();
        if (ok) emit uninstalled(id);
        return ok;
    }
    return false;
}

void ZedExtensionHost::applyContributions()
{
    m_serverCommands.clear();
    m_snippetAdds.clear();
    for (const ZedExtension &ext : m_extensions) {
        if (!ext.enabled) continue;
        const QDir dir(ext.path);
        for (const QString &rel : ext.languagePaths) {
            const QString path = dir.absoluteFilePath(rel);
            QFileInfo info(path);
            QString configPath = path;
            if (info.isDir()) configPath = path + QStringLiteral("/config.toml");
            QFile f(configPath);
            if (!f.open(QIODevice::ReadOnly)) continue;
            QString err;
            const QJsonObject cfg = parseMiniToml(f.readAll(), &err);
            if (cfg.isEmpty()) continue;
            const QString name = cfg.value(QStringLiteral("name")).toString();
            if (name.isEmpty()) continue;
            const QString grammar = cfg.value(QStringLiteral("grammar")).toString();
            const QString id = slugify(grammar.isEmpty() ? name : grammar);
            LanguageDefinition def;
            def.id = id;
            def.name = name;
            def.extensions = stringList(cfg.value(QStringLiteral("path_suffixes")));
            def.indentWidth = qBound(1, cfg.value(QStringLiteral("tab_size")).toInt(4), 8);
            def.useTabs = cfg.value(QStringLiteral("hard_tabs")).toBool(false);
            def.lineComment = stringList(cfg.value(QStringLiteral("line_comments"))).value(0);
            def.lspLanguageId = id;
            for (const QJsonValue &bv : cfg.value(QStringLiteral("brackets")).toArray()) {
                const QJsonObject bo = bv.toObject();
                const QString start = bo.value(QStringLiteral("start")).toString();
                const QString end = bo.value(QStringLiteral("end")).toString();
                if (start.size() == 1 && end.size() == 1)
                    def.brackets.insert(start.at(0), end.at(0));
            }
            LanguageRegistry::instance().registerLanguage(def);
        }
        for (const QString &rel : ext.snippetPaths) {
            const QString path = dir.absoluteFilePath(rel);
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly)) continue;
            const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
            QString lang = QFileInfo(path).completeBaseName();
            if (lang == QStringLiteral("snippets")) lang = QStringLiteral("*");
            for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
                QString prefix = it.key();
                QString body;
                if (it.value().isString()) {
                    body = it.value().toString();
                } else if (it.value().isObject()) {
                    const QJsonObject so = it.value().toObject();
                    const QJsonValue pv = so.value(QStringLiteral("prefix"));
                    if (pv.isString()) prefix = pv.toString();
                    else if (pv.isArray() && !pv.toArray().isEmpty()) prefix = pv.toArray().first().toString();
                    const QJsonValue bv = so.value(QStringLiteral("body"));
                    if (bv.isString()) body = bv.toString();
                    else if (bv.isArray()) {
                        QStringList lines;
                        for (const QJsonValue &line : bv.toArray()) lines << line.toString();
                        body = lines.join(QLatin1Char('\n'));
                    }
                }
                if (!prefix.isEmpty() && !body.isEmpty())
                    m_snippetAdds.append({lang, prefix, body});
            }
        }
        for (const QString &rel : ext.themePaths) {
            const QString path = dir.absoluteFilePath(rel);
            if (QFileInfo(path).isDir()) {
                for (const QString &themeFile : QDir(path).entryList({QStringLiteral("*.json")}, QDir::Files))
                    applyZedThemeFile(path + QLatin1Char('/') + themeFile, ext.id);
            } else {
                applyZedThemeFile(path, ext.id);
            }
        }
        // Language-server commands may be provided by the binary extension's
        // embedded metadata section (custom section) or manifest table.
        const QJsonObject metaServers = ext.wasm.metadata.value(QStringLiteral("language_servers")).toObject();
        const QJsonObject manifestServers = ext.manifest.value(QStringLiteral("language_servers")).toObject();
        for (auto it = manifestServers.constBegin(); it != manifestServers.constEnd(); ++it) {
            QJsonObject entry = it.value().toObject();
            const QJsonObject metaEntry = metaServers.value(it.key()).toObject();
            if (entry.value(QStringLiteral("command")).toString().isEmpty())
                entry.insert(QStringLiteral("command"), metaEntry.value(QStringLiteral("command")));
            if (!entry.contains(QStringLiteral("args")) && metaEntry.contains(QStringLiteral("args")))
                entry.insert(QStringLiteral("args"), metaEntry.value(QStringLiteral("args")));
            const QString command = entry.value(QStringLiteral("command")).toString();
            if (command.isEmpty()) continue;
            QStringList args;
            for (const QJsonValue &a : entry.value(QStringLiteral("args")).toArray()) args << a.toString();
            const QString language = entry.value(QStringLiteral("language")).toString();
            if (!language.isEmpty()) {
                m_serverCommands.insert(language, {command, args});
                if (const LanguageDefinition *def = LanguageRegistry::instance().language(slugify(language))) {
                    LanguageDefinition updated = *def;
                    updated.languageServer = {command, args};
                    LanguageRegistry::instance().registerLanguage(updated);
                }
            }
        }
    }
    // Snippets are re-applied through the optional store attached by IdePage.
    if (m_snippetStore) {
        for (const auto &add : m_snippetAdds)
            m_snippetStore->addSnippet(add.lang, add.prefix, add.body);
    }
    emit contributionsChanged();
}
