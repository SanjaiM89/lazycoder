#include "ide/ui/Snippets.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>

SnippetStore::SnippetStore(QObject *parent) : QObject(parent) { scan(); }

QStringList SnippetStore::prefixes(const QString &lang) const {
    return m_data.value(lang).keys();
}

QString SnippetStore::expand(const QString &lang, const QString &prefix) const {
    QString body = m_data.value(lang).value(prefix);
    body.remove(QStringLiteral("$0"));
    body.replace(QStringLiteral("$1"), QString());
    return body;
}

void SnippetStore::scan() {
    m_data.clear();
    const QString base =
        QStandardPaths::writableLocation(QStandardPaths::HomeLocation) + QStringLiteral("/.viginity/snippets");
    for (const QString &file : QDir(base).entryList({QStringLiteral("*.json")})) {
        const QString lang = file.chopped(5);
        QFile f(base + QLatin1Char('/') + file);
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        for (auto it = o.begin(); it != o.end(); ++it) m_data[lang].insert(it.key(), it.value().toString());
    }
}

void SnippetStore::addSnippet(const QString &lang, const QString &prefix, const QString &body) {
    if (lang.isEmpty() || prefix.isEmpty() || body.isEmpty()) return;
    m_data[lang].insert(prefix, body);
}
