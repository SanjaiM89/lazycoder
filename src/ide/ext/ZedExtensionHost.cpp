#include "ide/ext/ZedExtensionHost.h"
#include "ide/ext/MiniToml.h"
#include "ide/languages/LanguageRegistry.h"
#include "ide/ui/Snippets.h"
#include "ide/ui/ThemeRegistry.h"
#include "ui/fileparsers.h"

#include "core/paths.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTimer>
#include <QUrl>
#include <QUuid>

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

QString firstString(const QJsonObject &o, const QStringList &keys)
{
    for (const QString &key : keys) {
        const QJsonValue v = o.value(key);
        if (v.isString() && !v.toString().trimmed().isEmpty()) return v.toString().trimmed();
    }
    return {};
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

bool safeRelativePath(const QString &path)
{
    if (path.isEmpty() || path.startsWith(QLatin1Char('/')) || path.contains(QLatin1Char(':')))
        return false;
    for (const QString &part : path.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (part == QStringLiteral("..") || part == QStringLiteral(".")) return false;
    }
    return true;
}

} // namespace

ZedExtensionHost::ZedExtensionHost(QObject *parent, const QString &settingsFile)
    : QObject(parent), m_settingsFile(settingsFile)
{
    // AI Chat is built into the IDE now. Remove the legacy auto-seeded
    // extension folder from older profiles so it does not linger as an
    // installable/installed extension.
    const QString legacyAi = baseDir() + QStringLiteral("/lazycoder-ai-chat");
    if (QFileInfo::exists(legacyAi + QStringLiteral("/extension.toml"))) {
        QDir(legacyAi).removeRecursively();
        QStringList disabled = disabledIds();
        if (disabled.removeAll(QStringLiteral("lazycoder-ai-chat"))) setDisabledIds(disabled);
    }
    loadCatalogFrom(QString());
    scan();
}

ZedExtensionHost::~ZedExtensionHost() = default;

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

QString ZedExtensionHost::catalogResourcePath()
{
    return QStringLiteral(":/extensions/catalog.json");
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

const ZedExtension *ZedExtensionHost::extension(const QString &id) const
{
    for (const ZedExtension &e : m_extensions)
        if (e.id == id) return &e;
    return nullptr;
}

bool ZedExtensionHost::isInstalled(const QString &id) const
{
    return extension(id) != nullptr;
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

bool ZedExtensionHost::suffixMatches(const QString &fileNameLower, const QString &suffix)
{
    QString s = suffix.trimmed().toLower();
    while (s.startsWith(QLatin1Char('.'))) s.remove(0, 1);
    if (s.isEmpty()) return false;
    return fileNameLower.endsWith(QLatin1Char('.') + s) || fileNameLower == s;
}

void ZedExtensionHost::loadCatalogFrom(const QString &path)
{
    m_catalog.clear();
    QString source = path;
    if (source.isEmpty()) {
        const QString env = qEnvironmentVariable("LAZYCODER_EXTENSION_CATALOG");
        if (!env.isEmpty() && QFileInfo::exists(env)) source = env;
        else source = catalogResourcePath();
    }
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) {
        emit catalogChanged();
        return;
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    QJsonArray array;
    if (document.isArray()) array = document.array();
    else if (document.isObject()) array = document.object().value(QStringLiteral("extensions")).toArray();
    for (const QJsonValue &value : array) {
        const QJsonObject o = value.toObject();
        ExtensionCatalogEntry e;
        e.id = o.value(QStringLiteral("id")).toString().trimmed();
        e.name = o.value(QStringLiteral("name")).toString().trimmed();
        e.version = o.value(QStringLiteral("version")).toString().trimmed();
        if (e.id.isEmpty() || e.name.isEmpty()) continue;
        e.description = o.value(QStringLiteral("description")).toString();
        e.publisher = o.value(QStringLiteral("publisher")).toString();
        e.repository = o.value(QStringLiteral("repository")).toString();
        e.downloadUrl = firstString(o, {QStringLiteral("downloadUrl"), QStringLiteral("download_url")});
        e.homepage = o.value(QStringLiteral("homepage")).toString();
        e.source = o.value(QStringLiteral("source")).toString();
        e.authors = stringList(o.value(QStringLiteral("authors")));
        e.categories = stringList(o.value(QStringLiteral("categories")));
        e.tags = stringList(o.value(QStringLiteral("tags")));
        e.languages = stringList(o.value(QStringLiteral("languages")));
        e.pathSuffixes = stringList(o.value(QStringLiteral("pathSuffixes")));
        if (e.pathSuffixes.isEmpty()) e.pathSuffixes = stringList(o.value(QStringLiteral("path_suffixes")));
        e.fileNames = stringList(o.value(QStringLiteral("fileNames")));
        if (e.fileNames.isEmpty()) e.fileNames = stringList(o.value(QStringLiteral("file_names")));
        e.contentSuffixes = stringList(o.value(QStringLiteral("contentSuffixes")));
        if (e.contentSuffixes.isEmpty()) e.contentSuffixes = stringList(o.value(QStringLiteral("content_suffixes")));
        e.contentMarkers = stringList(o.value(QStringLiteral("contentMarkers")));
        if (e.contentMarkers.isEmpty()) e.contentMarkers = stringList(o.value(QStringLiteral("content_markers")));
        e.features = stringList(o.value(QStringLiteral("features")));
        e.provides = stringList(o.value(QStringLiteral("provides")));
        e.priority = o.value(QStringLiteral("priority")).toInt(10);
        e.size = qint64(o.value(QStringLiteral("size")).toDouble());
        e.featured = o.value(QStringLiteral("featured")).toBool();
        m_catalog.append(e);
    }
}

void ZedExtensionHost::setCatalogOverride(const QString &path)
{
    m_catalogOverride = path;
    reloadCatalog();
}

void ZedExtensionHost::reloadCatalog()
{
    loadCatalogFrom(m_catalogOverride);
    emit catalogChanged();
}

const ExtensionCatalogEntry *ZedExtensionHost::catalogEntry(const QString &id) const
{
    for (const ExtensionCatalogEntry &entry : m_catalog)
        if (entry.id == id) return &entry;
    return nullptr;
}

const ExtensionCatalogEntry *ZedExtensionHost::suggestionForFile(const QString &filePath,
                                                                  const QString &content) const
{
    if (filePath.isEmpty()) return nullptr;
    const QFileInfo info(filePath);
    const QString fileName = info.fileName().toLower();
    const QString suffix = info.suffix().toLower();
    const QString contentLower = content.toLower();
    const ExtensionCatalogEntry *best = nullptr;
    int bestScore = -1;
    for (const ExtensionCatalogEntry &entry : m_catalog) {
        if (isInstalled(entry.id)) continue;
        int score = -1;
        for (const QString &name : entry.fileNames) {
            if (name.trimmed().toLower() == fileName)
                score = qMax(score, 300 + entry.priority);
        }
        for (const QString &pattern : entry.pathSuffixes) {
            if (suffixMatches(fileName, pattern))
                score = qMax(score, 200 + entry.priority);
        }
        if (!contentLower.isEmpty() && !entry.contentMarkers.isEmpty()) {
            bool suffixOk = false;
            for (const QString &pattern : entry.contentSuffixes) {
                if (suffixMatches(fileName, pattern)) { suffixOk = true; break; }
            }
            if (suffixOk) {
                for (const QString &marker : entry.contentMarkers) {
                    if (!marker.isEmpty() && contentLower.contains(marker.toLower())) {
                        score = qMax(score, 250 + entry.priority);
                        break;
                    }
                }
            }
        }
        if (score > bestScore) {
            bestScore = score;
            best = &entry;
        }
    }
    return best;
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
    ext.features = stringList(manifest.value(QStringLiteral("features")));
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
    for (const QJsonValue &cv : manifest.value(QStringLiteral("capabilities")).toArray()) {
        const QString kind = cv.toObject().value(QStringLiteral("kind")).toString().trimmed();
        if (!kind.isEmpty() && !ext.capabilityKinds.contains(kind)) ext.capabilityKinds.append(kind);
    }
    if (!ext.languagePaths.isEmpty()) ext.provides.append(QStringLiteral("languages"));
    if (!ext.grammarNames.isEmpty()) ext.provides.append(QStringLiteral("grammars"));
    if (!ext.themePaths.isEmpty()) ext.provides.append(QStringLiteral("themes"));
    if (!ext.snippetPaths.isEmpty()) ext.provides.append(QStringLiteral("snippets"));
    if (!ext.languageServerNames.isEmpty()) ext.provides.append(QStringLiteral("language servers"));
    if (!ext.debugAdapterNames.isEmpty()) ext.provides.append(QStringLiteral("debug adapters"));
    if (!stringList(manifest.value(QStringLiteral("icon_themes"))).isEmpty()) ext.provides.append(QStringLiteral("icon themes"));
    for (const QString &feature : ext.features) {
        if (!ext.provides.contains(feature)) ext.provides.append(feature);
    }
    if (ext.provides.isEmpty()) ext.provides.append(QStringLiteral("binary"));
    if (out) *out = ext;
    return true;
}

void ZedExtensionHost::scan()
{
    m_extensions.clear();
    m_errors.clear();
    const QString base = baseDir();
    const QStringList dirs = QDir(base).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &d : dirs) {
        if (d.startsWith(QLatin1Char('.'))) continue;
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

bool ZedExtensionHost::extractArchive(const QString &archivePath, const QString &expectedId,
                                      QString *error,
                                      const std::function<void(int, const QString &)> &progress,
                                      QString *installedId)
{
    if (progress) progress(0, QStringLiteral("Reading package…"));
    const lazycoder::ArchiveContents archive =
        lazycoder::readZipBounded(archivePath, 64LL * 1024 * 1024, 3000);
    if (!archive.error.isEmpty()) {
        if (error) *error = archive.error;
        return false;
    }
    if (archive.entries.isEmpty()) {
        if (error) *error = QStringLiteral("extension package is empty");
        return false;
    }
    QHash<QString, QByteArray> files;
    for (auto it = archive.entries.cbegin(); it != archive.entries.cend(); ++it) {
        QString name = it.key();
        name.replace(QLatin1Char('\\'), QLatin1Char('/'));
        while (name.startsWith(QStringLiteral("./"))) name.remove(0, 2);
        if (name.isEmpty() || name.endsWith(QLatin1Char('/'))) continue;
        if (!safeRelativePath(name)) {
            if (error) *error = QStringLiteral("unsafe path in extension package: %1").arg(name);
            return false;
        }
        files.insert(name, it.value());
    }
    if (!files.contains(QStringLiteral("extension.toml"))) {
        QString prefix;
        for (auto it = files.cbegin(); it != files.cend(); ++it) {
            if (!it.key().endsWith(QStringLiteral("/extension.toml"))) continue;
            const QString candidate = it.key().chopped(QStringLiteral("extension.toml").size());
            if (prefix.isEmpty()) prefix = candidate;
            else if (prefix != candidate) { prefix.clear(); break; }
        }
        if (!prefix.isEmpty()) {
            QHash<QString, QByteArray> stripped;
            for (auto it = files.cbegin(); it != files.cend(); ++it) {
                if (!it.key().startsWith(prefix)) continue;
                const QString rel = it.key().mid(prefix.size());
                if (!rel.isEmpty() && safeRelativePath(rel)) stripped.insert(rel, it.value());
            }
            files = std::move(stripped);
        }
    }
    if (!files.contains(QStringLiteral("extension.toml"))) {
        if (error) *error = QStringLiteral("package is missing extension.toml");
        return false;
    }
    if (!files.contains(QStringLiteral("extension.wasm"))) {
        if (error) *error = QStringLiteral("package is missing extension.wasm");
        return false;
    }
    QString tomlError;
    const QJsonObject manifest = parseMiniToml(files.value(QStringLiteral("extension.toml")), &tomlError);
    const QString id = manifest.value(QStringLiteral("id")).toString().trimmed();
    static const QRegularExpression idRx(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
    if (id.isEmpty() || !idRx.match(id).hasMatch()) {
        if (error) *error = QStringLiteral("invalid extension id in package: %1").arg(tomlError.isEmpty() ? id : tomlError);
        return false;
    }
    if (!expectedId.isEmpty() && id != expectedId) {
        if (error) *error = QStringLiteral("package id '%1' does not match '%2'").arg(id, expectedId);
        return false;
    }
    const WasmInfo wasm = inspectWasmBinary(files.value(QStringLiteral("extension.wasm")));
    if (!wasm.valid) {
        if (error) *error = QStringLiteral("invalid extension.wasm: %1").arg(wasm.error);
        return false;
    }
    if (progress) progress(3, QStringLiteral("Extracting…"));
    const QString staging = extensionsDir() + QStringLiteral("/.staging-") + id + QLatin1Char('-')
        + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!QDir().mkpath(staging)) {
        if (error) *error = QStringLiteral("cannot create extension staging directory");
        return false;
    }
    int written = 0;
    const int total = qMax(1, int(files.size()));
    for (auto it = files.cbegin(); it != files.cend(); ++it) {
        const QString target = staging + QLatin1Char('/') + it.key();
        if (!QDir().mkpath(QFileInfo(target).absolutePath())) {
            QDir(staging).removeRecursively();
            if (error) *error = QStringLiteral("cannot write %1").arg(it.key());
            return false;
        }
        QFile out(target);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(it.value()) != it.value().size()) {
            QDir(staging).removeRecursively();
            if (error) *error = QStringLiteral("cannot write %1").arg(it.key());
            return false;
        }
        ++written;
        if (progress) progress(5 + written * 90 / total, QStringLiteral("Installing…"));
    }
    ZedExtension parsed;
    QString parseError;
    if (!parseExtensionDir(staging, &parsed, &parseError)) {
        QDir(staging).removeRecursively();
        if (error) *error = parseError;
        return false;
    }
    const QString targetDir = extensionsDir() + QLatin1Char('/') + id;
    if (QDir(targetDir).exists() && !QDir(targetDir).removeRecursively()) {
        QDir(staging).removeRecursively();
        if (error) *error = QStringLiteral("cannot replace existing extension");
        return false;
    }
    if (!QDir().rename(staging, targetDir)) {
        if (!copyDirRecursive(staging, targetDir)) {
            QDir(staging).removeRecursively();
            if (error) *error = QStringLiteral("cannot install extension files");
            return false;
        }
        QDir(staging).removeRecursively();
    }
    if (progress) progress(100, QStringLiteral("Installed"));
    if (installedId) *installedId = id;
    return true;
}

bool ZedExtensionHost::installFromArchive(const QString &archivePath, const QString &expectedId,
                                          QString *error)
{
    QString id;
    if (!extractArchive(archivePath, expectedId, error, {}, &id)) return false;
    scan();
    applyContributions();
    emit installed(id);
    return true;
}

QNetworkAccessManager *ZedExtensionHost::networkManager()
{
    if (!m_network) m_network = new QNetworkAccessManager(this);
    return m_network;
}

void ZedExtensionHost::finishCatalogInstall(const QString &id, bool success, const QString &error)
{
    m_installing.removeAll(id);
    if (!success) {
        emit installError(id, error);
        emit installFinished(id, false, error);
        return;
    }
    emit installFinished(id, true, QString());
}

void ZedExtensionHost::failCatalogInstall(const QString &id, const QString &error)
{
    finishCatalogInstall(id, false, error);
}

void ZedExtensionHost::installFromCatalog(const QString &id)
{
    const ExtensionCatalogEntry *entry = catalogEntry(id);
    if (!entry) {
        emit installError(id, QStringLiteral("extension is not in the catalog"));
        emit installFinished(id, false, QStringLiteral("extension is not in the catalog"));
        return;
    }
    if (isInstalled(id)) {
        emit installError(id, QStringLiteral("extension is already installed"));
        emit installFinished(id, false, QStringLiteral("extension is already installed"));
        return;
    }
    if (m_installing.contains(id)) return;
    m_installing.append(id);
    emit installStarted(id);
    emit installProgress(id, 0, QStringLiteral("Preparing download…"));
    const QString urlText = entry->downloadUrl;
    if (urlText.isEmpty()) {
        failCatalogInstall(id, QStringLiteral("extension has no download URL"));
        return;
    }
    QString localPath;
    const QUrl url(urlText);
    if (url.isLocalFile()) localPath = url.toLocalFile();
    else if (!url.scheme().contains(QStringLiteral("http")) && !urlText.contains(QStringLiteral("://")))
        localPath = urlText;
    if (!localPath.isEmpty()) {
        QTimer::singleShot(0, this, [this, id, localPath]() {
            emit installProgress(id, 25, QStringLiteral("Reading package…"));
            QString error;
            const bool ok = extractArchive(localPath, id, &error,
                [this, id](int percent, const QString &stage) {
                    emit installProgress(id, 25 + percent * 74 / 100, stage);
                });
            if (!ok) {
                failCatalogInstall(id, error);
                return;
            }
            scan();
            applyContributions();
            emit installProgress(id, 100, QStringLiteral("Installed"));
            emit installed(id);
            finishCatalogInstall(id, true, QString());
        });
        return;
    }
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LazyCoder-IDE/1.0"));
    QNetworkReply *reply = networkManager()->get(request);
    connect(reply, &QNetworkReply::downloadProgress, this,
            [this, id](qint64 received, qint64 total) {
                if (!m_installing.contains(id)) return;
                const int percent = total > 0
                    ? int(qBound<qint64>(qint64(0), received * 80 / total, qint64(80)))
                    : 4;
                emit installProgress(id, percent, QStringLiteral("Downloading…"));
            });
    connect(reply, &QNetworkReply::finished, this, [this, id, reply]() {
        const QString errorText = reply->error() == QNetworkReply::NoError
            ? QString()
            : QStringLiteral("download failed: %1").arg(reply->errorString());
        const QByteArray data = reply->readAll();
        reply->deleteLater();
        if (!m_installing.contains(id)) return;
        if (!errorText.isEmpty()) {
            failCatalogInstall(id, errorText);
            return;
        }
        if (data.size() > 64 * 1024 * 1024) {
            failCatalogInstall(id, QStringLiteral("extension package is too large"));
            return;
        }
        QTemporaryFile temp(QDir::tempPath() + QStringLiteral("/lazycoder-ext-XXXXXX.zip"));
        temp.setAutoRemove(true);
        if (!temp.open() || temp.write(data) != data.size() || !temp.flush()) {
            failCatalogInstall(id, QStringLiteral("cannot write downloaded package"));
            return;
        }
        temp.close();
        emit installProgress(id, 82, QStringLiteral("Verifying package…"));
        QString error;
        const bool ok = extractArchive(temp.fileName(), id, &error,
            [this, id](int percent, const QString &stage) {
                emit installProgress(id, 82 + percent * 17 / 100, stage);
            });
        temp.remove();
        if (!ok) {
            failCatalogInstall(id, error);
            return;
        }
        scan();
        applyContributions();
        emit installProgress(id, 100, QStringLiteral("Installed"));
        emit installed(id);
        finishCatalogInstall(id, true, QString());
    });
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
    LanguageRegistry::instance().clear();
    if (m_snippetStore) m_snippetStore->scan();

    auto parseTool = [](const QJsonValue &value) {
        LanguageDefinition::ExternalTool tool;
        const QJsonObject o = value.toObject();
        tool.program = firstString(o, {QStringLiteral("program"), QStringLiteral("command")});
        tool.arguments = stringList(o.value(QStringLiteral("arguments")));
        if (tool.arguments.isEmpty()) tool.arguments = stringList(o.value(QStringLiteral("args")));
        return tool;
    };

    QMap<QString, QPair<QString, QStringList>> serverUpdates;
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
            if (def.extensions.isEmpty()) def.extensions = stringList(cfg.value(QStringLiteral("pathSuffixes")));
            def.fileNames = stringList(cfg.value(QStringLiteral("file_names")));
            if (def.fileNames.isEmpty()) def.fileNames = stringList(cfg.value(QStringLiteral("fileNames")));
            def.shebangPatterns = stringList(cfg.value(QStringLiteral("shebang_patterns")));
            if (def.shebangPatterns.isEmpty()) def.shebangPatterns = stringList(cfg.value(QStringLiteral("shebangPatterns")));
            def.keywords = stringList(cfg.value(QStringLiteral("keywords")));
            def.indentAfter = stringList(cfg.value(QStringLiteral("indent_after")));
            if (def.indentAfter.isEmpty()) def.indentAfter = stringList(cfg.value(QStringLiteral("indentAfter")));
            def.indentWidth = qBound(1, cfg.value(QStringLiteral("tab_size")).toInt(4), 8);
            def.useTabs = cfg.value(QStringLiteral("hard_tabs")).toBool(false);
            def.lineComment = stringList(cfg.value(QStringLiteral("line_comments"))).value(0);
            if (def.lineComment.isEmpty()) def.lineComment = cfg.value(QStringLiteral("line_comment")).toString();
            const QJsonValue blockComment = cfg.value(QStringLiteral("block_comment"));
            if (blockComment.isObject()) {
                const QJsonObject bc = blockComment.toObject();
                def.blockCommentStart = bc.value(QStringLiteral("start")).toString();
                def.blockCommentEnd = bc.value(QStringLiteral("end")).toString();
            } else if (blockComment.isArray() && blockComment.toArray().size() >= 2) {
                def.blockCommentStart = blockComment.toArray().at(0).toString();
                def.blockCommentEnd = blockComment.toArray().at(1).toString();
            }
            def.lspLanguageId = cfg.value(QStringLiteral("lsp_language_id")).toString();
            if (def.lspLanguageId.isEmpty()) def.lspLanguageId = id;
            def.formatter = parseTool(cfg.value(QStringLiteral("formatter")));
            def.run = parseTool(cfg.value(QStringLiteral("run")));
            def.build = parseTool(cfg.value(QStringLiteral("build")));
            def.debugger = parseTool(cfg.value(QStringLiteral("debugger")));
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
        QStringList serverKeys = manifestServers.keys();
        for (const QString &key : metaServers.keys())
            if (!serverKeys.contains(key)) serverKeys.append(key);
        for (const QString &key : serverKeys) {
            QJsonObject entry = manifestServers.value(key).toObject();
            const QJsonObject metaEntry = metaServers.value(key).toObject();
            if (entry.value(QStringLiteral("command")).toString().isEmpty())
                entry.insert(QStringLiteral("command"), metaEntry.value(QStringLiteral("command")));
            if (!entry.contains(QStringLiteral("args")) && metaEntry.contains(QStringLiteral("args")))
                entry.insert(QStringLiteral("args"), metaEntry.value(QStringLiteral("args")));
            const QString command = entry.value(QStringLiteral("command")).toString();
            if (command.isEmpty()) continue;
            QStringList args;
            for (const QJsonValue &a : entry.value(QStringLiteral("args")).toArray()) args << a.toString();
            QStringList languages = stringList(entry.value(QStringLiteral("languages")));
            if (languages.isEmpty()) {
                const QString single = entry.value(QStringLiteral("language")).toString();
                if (!single.isEmpty()) languages.append(single);
            }
            for (const QString &language : languages) {
                const QString langId = slugify(language);
                if (!langId.isEmpty()) serverUpdates.insert(langId, {command, args});
            }
        }
    }
    for (auto it = serverUpdates.cbegin(); it != serverUpdates.cend(); ++it) {
        m_serverCommands.insert(it.key(), it.value());
        if (const LanguageDefinition *def = LanguageRegistry::instance().language(it.key())) {
            LanguageDefinition updated = *def;
            updated.languageServer = {it.value().first, it.value().second};
            if (updated.lspLanguageId.isEmpty()) updated.lspLanguageId = it.key();
            LanguageRegistry::instance().registerLanguage(updated);
        }
    }
    if (m_snippetStore) {
        for (const auto &add : m_snippetAdds)
            m_snippetStore->addSnippet(add.lang, add.prefix, add.body);
    }
    emit contributionsChanged();
}
