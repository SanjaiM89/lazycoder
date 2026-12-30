#pragma once
#include <QMap>
#include <QObject>
#include <QString>

// Snippets: prefix -> body with $1/$0 tab stops (subset).
// Loaded from <LazyCoder user data>/ide-snippets/<lang>.json {prefix: body}.
class SnippetStore : public QObject {
    Q_OBJECT
public:
    explicit SnippetStore(QObject *parent = nullptr);
    QStringList prefixes(const QString &lang) const;
    QString expand(const QString &lang, const QString &prefix) const;
    void scan();
    // Register a snippet from an installed extension's contributes.snippets.
    void addSnippet(const QString &lang, const QString &prefix, const QString &body);

private:
    QMap<QString, QMap<QString, QString>> m_data;
};
