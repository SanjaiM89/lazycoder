#include "ide/languages/LanguageRegistry.h"

#include <QFileInfo>
#include <QDirIterator>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>

LanguageRegistry &LanguageRegistry::instance() {
    static LanguageRegistry registry;
    return registry;
}

LanguageRegistry::LanguageRegistry() = default;

void LanguageRegistry::clear() {
    m_languages.clear();
    m_extensions.clear();
    m_fileNames.clear();
}

void LanguageRegistry::registerLanguage(LanguageDefinition definition) {
    definition.id = definition.id.trimmed().toLower();
    if (definition.id.isEmpty() || definition.name.isEmpty()) return;
    const QString id = definition.id;
    for (QString ext : definition.extensions) {
        ext = ext.trimmed().toLower();
        while (ext.startsWith(QLatin1Char('.'))) ext.remove(0, 1);
        if (!ext.isEmpty()) m_extensions.insert(ext, id);
    }
    for (QString name : definition.fileNames) {
        name = name.trimmed().toLower();
        if (!name.isEmpty()) m_fileNames.insert(name, id);
    }
    if (auto existing = m_languages.find(id); existing != m_languages.end()) {
        LanguageDefinition merged = std::move(definition);
        const LanguageDefinition &old = existing.value();
        auto unite = [](QStringList &target, const QStringList &extra) {
            for (const QString &item : extra)
                if (!item.isEmpty() && !target.contains(item)) target.append(item);
        };
        unite(merged.extensions, old.extensions);
        unite(merged.fileNames, old.fileNames);
        unite(merged.mimeTypes, old.mimeTypes);
        unite(merged.shebangPatterns, old.shebangPatterns);
        unite(merged.keywords, old.keywords);
        unite(merged.indentAfter, old.indentAfter);
        if (merged.lineComment.isEmpty()) merged.lineComment = old.lineComment;
        if (merged.blockCommentStart.isEmpty()) merged.blockCommentStart = old.blockCommentStart;
        if (merged.blockCommentEnd.isEmpty()) merged.blockCommentEnd = old.blockCommentEnd;
        for (auto it = old.brackets.cbegin(); it != old.brackets.cend(); ++it)
            if (!merged.brackets.contains(it.key())) merged.brackets.insert(it.key(), it.value());
        if (merged.lspLanguageId.isEmpty()) merged.lspLanguageId = old.lspLanguageId;
        if (merged.languageServer.program.isEmpty()) merged.languageServer = old.languageServer;
        if (merged.formatter.program.isEmpty()) merged.formatter = old.formatter;
        if (merged.debugger.program.isEmpty()) merged.debugger = old.debugger;
        if (merged.build.program.isEmpty()) merged.build = old.build;
        if (merged.run.program.isEmpty()) merged.run = old.run;
        existing.value() = std::move(merged);
        return;
    }
    m_languages.insert(id, std::move(definition));
}

bool LanguageRegistry::loadManifest(const QString &filePath, QString *error) {
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("Cannot open language manifest: ") + file.errorString();
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (!document.isObject()) {
        if (error) *error = QStringLiteral("Invalid language manifest: ") + parseError.errorString();
        return false;
    }
    const QJsonObject root = document.object();
    LanguageDefinition d;
    d.id = root.value(QStringLiteral("id")).toString();
    d.name = root.value(QStringLiteral("name")).toString();
    auto strings = [](const QJsonValue &value) {
        QStringList result;
        for (const QJsonValue &entry : value.toArray())
            if (entry.isString()) result.append(entry.toString());
        return result;
    };
    d.extensions = strings(root.value(QStringLiteral("extensions")));
    d.fileNames = strings(root.value(QStringLiteral("fileNames")));
    d.mimeTypes = strings(root.value(QStringLiteral("mimeTypes")));
    d.shebangPatterns = strings(root.value(QStringLiteral("shebangPatterns")));
    d.keywords = strings(root.value(QStringLiteral("keywords")));
    d.indentAfter = strings(root.value(QStringLiteral("indentAfter")));
    d.lineComment = root.value(QStringLiteral("lineComment")).toString();
    d.blockCommentStart = root.value(QStringLiteral("blockCommentStart")).toString();
    d.blockCommentEnd = root.value(QStringLiteral("blockCommentEnd")).toString();
    d.indentWidth = qBound(1, root.value(QStringLiteral("indentWidth")).toInt(4), 8);
    d.useTabs = root.value(QStringLiteral("useTabs")).toBool(false);
    const QJsonObject brackets = root.value(QStringLiteral("brackets")).toObject();
    for (auto it = brackets.begin(); it != brackets.end(); ++it)
        if (it.key().size() == 1 && it.value().toString().size() == 1)
            d.brackets.insert(it.key().at(0), it.value().toString().at(0));
    const QJsonObject lsp = root.value(QStringLiteral("lsp")).toObject();
    d.lspLanguageId = lsp.value(QStringLiteral("languageId")).toString();
    auto tool = [&strings](const QJsonValue &value) {
        const QJsonObject object = value.toObject();
        return LanguageDefinition::ExternalTool{object.value(QStringLiteral("program")).toString(),
                                                strings(object.value(QStringLiteral("arguments")))};
    };
    d.languageServer = tool(lsp);
    d.formatter = tool(root.value(QStringLiteral("formatter")));
    d.debugger = tool(root.value(QStringLiteral("debugger")));
    d.build = tool(root.value(QStringLiteral("build")));
    d.run = tool(root.value(QStringLiteral("run")));
    if (d.id.trimmed().isEmpty() || d.name.trimmed().isEmpty()) {
        if (error) *error = QStringLiteral("Language manifest requires non-empty id and name.");
        return false;
    }
    registerLanguage(std::move(d));
    return true;
}

int LanguageRegistry::loadDirectory(const QString &directory, QStringList *errors) {
    int loaded = 0;
    QDirIterator files(directory, {QStringLiteral("language.json")}, QDir::Files,
                       QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QString path = files.next();
        QString error;
        if (loadManifest(path, &error)) ++loaded;
        else if (errors) errors->append(path + QStringLiteral(": ") + error);
    }
    return loaded;
}

const LanguageDefinition *LanguageRegistry::language(const QString &id) const {
    const auto it = m_languages.constFind(id.trimmed().toLower());
    return it == m_languages.cend() ? nullptr : &it.value();
}

const LanguageDefinition *LanguageRegistry::languageForExtension(const QString &extension) const {
    const QString ext = extension.trimmed().remove(QLatin1Char('.')).toLower();
    const auto it = m_extensions.constFind(ext);
    return it == m_extensions.cend() ? nullptr : language(it.value());
}

const LanguageDefinition *LanguageRegistry::detect(const QString &filePath,
                                                    const QByteArray &initialBytes) const {
    const QFileInfo info(filePath);
    const QString fileName = info.fileName().toLower();
    const auto byName = m_fileNames.constFind(fileName);
    if (byName != m_fileNames.cend()) return language(byName.value());

    QString bestId;
    int bestLength = -1;
    for (auto it = m_extensions.cbegin(); it != m_extensions.cend(); ++it) {
        if (it.key().size() <= bestLength) continue;
        if (fileName.endsWith(QLatin1Char('.') + it.key())) {
            bestLength = it.key().size();
            bestId = it.value();
        }
    }
    if (!bestId.isEmpty()) {
        if (const auto *byExt = language(bestId)) return byExt;
    }

    const QString firstLine = QString::fromUtf8(initialBytes.left(512)).section(QLatin1Char('\n'), 0, 0);
    if (!firstLine.startsWith(QStringLiteral("#!"))) return nullptr;
    for (auto it = m_languages.cbegin(); it != m_languages.cend(); ++it) {
        for (const QString &pattern : it->shebangPatterns) {
            if (firstLine.contains(QRegularExpression(QRegularExpression::escape(pattern),
                                                     QRegularExpression::CaseInsensitiveOption)))
                return &it.value();
        }
    }
    return nullptr;
}

QVector<LanguageDefinition> LanguageRegistry::languages() const {
    QVector<LanguageDefinition> result;
    result.reserve(m_languages.size());
    for (const auto &definition : m_languages) result.append(definition);
    std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    });
    return result;
}

QStringList LanguageRegistry::languageIds() const {
    QStringList result = m_languages.keys();
    result.sort();
    return result;
}
