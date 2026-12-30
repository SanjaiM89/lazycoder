#pragma once

#include <QHash>
#include <QMap>
#include <QByteArray>
#include <QStringList>
#include <QVector>

// Declarative language metadata shared by the editor, syntax layer, LSP and
// external-tool integrations. Language-specific behavior belongs here or in a
// language plugin, not in CodeEditor.
struct LanguageDefinition {
    struct ExternalTool {
        QString program;
        QStringList arguments;
    };

    QString id;
    QString name;
    QStringList extensions;
    QStringList fileNames;
    QStringList mimeTypes;
    QStringList shebangPatterns;
    QStringList keywords;
    QStringList indentAfter;
    QString lineComment;
    QString blockCommentStart;
    QString blockCommentEnd;
    QMap<QChar, QChar> brackets;
    int indentWidth = 4;
    bool useTabs = false;
    QString lspLanguageId;
    ExternalTool languageServer;
    ExternalTool formatter;
    ExternalTool debugger;
    ExternalTool build;
    ExternalTool run;
};

class LanguageRegistry final {
public:
    static LanguageRegistry &instance();

    void registerLanguage(LanguageDefinition definition);
    void clear();
    bool loadManifest(const QString &filePath, QString *error = nullptr);
    int loadDirectory(const QString &directory, QStringList *errors = nullptr);
    const LanguageDefinition *language(const QString &id) const;
    const LanguageDefinition *languageForExtension(const QString &extension) const;
    const LanguageDefinition *detect(const QString &filePath,
                                     const QByteArray &initialBytes = {}) const;
    QVector<LanguageDefinition> languages() const;
    QStringList languageIds() const;

private:
    LanguageRegistry();
    QHash<QString, LanguageDefinition> m_languages;
    QHash<QString, QString> m_extensions;
    QHash<QString, QString> m_fileNames;
};
