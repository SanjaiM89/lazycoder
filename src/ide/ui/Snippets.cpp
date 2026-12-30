#include "ide/ui/Snippets.h"
#include "core/paths.h"
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonValue>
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
    const QString base = lazycoder::paths::userDataDir() + QStringLiteral("/ide-snippets");
    for (const QString &file : QDir(base).entryList({QStringLiteral("*.json")})) {
        const QString lang = file.chopped(5);
        QFile f(base + QLatin1Char('/') + file);
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        for (auto it = o.begin(); it != o.end(); ++it) {
            QString prefix = it.key();
            QString body;
            if (it.value().isString()) {
                body = it.value().toString();
            } else if (it.value().isObject()) {
                const QJsonObject entry = it.value().toObject();
                const QJsonValue pv = entry.value(QStringLiteral("prefix"));
                if (pv.isString()) prefix = pv.toString();
                else if (pv.isArray() && !pv.toArray().isEmpty()) prefix = pv.toArray().first().toString();
                const QJsonValue bv = entry.value(QStringLiteral("body"));
                if (bv.isString()) body = bv.toString();
                else if (bv.isArray()) {
                    QStringList lines;
                    for (const QJsonValue &line : bv.toArray()) lines << line.toString();
                    body = lines.join(QLatin1Char('\n'));
                }
            }
            if (!prefix.isEmpty() && !body.isEmpty()) m_data[lang].insert(prefix, body);
        }
    }
}

void SnippetStore::addSnippet(const QString &lang, const QString &prefix, const QString &body) {
    if (lang.isEmpty() || prefix.isEmpty() || body.isEmpty()) return;
    m_data[lang].insert(prefix, body);
}
