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

namespace {

QString expandPlaceholders(const QString &body)
{
    QString out;
    out.reserve(body.size());
    int i = 0;
    while (i < body.size()) {
        const QChar c = body.at(i);
        if (c == QLatin1Char('\\') && i + 1 < body.size()) {
            out += body.at(i + 1);
            i += 2;
            continue;
        }
        if (c != QLatin1Char('$')) {
            out += c;
            ++i;
            continue;
        }
        if (i + 1 >= body.size()) {
            out += c;
            ++i;
            continue;
        }
        const QChar next = body.at(i + 1);
        if (next.isDigit()) {
            int j = i + 1;
            while (j < body.size() && body.at(j).isDigit()) ++j;
            i = j;
            continue;
        }
        if (next == QLatin1Char('{')) {
            int depth = 1;
            int j = i + 2;
            while (j < body.size() && depth > 0) {
                if (body.at(j) == QLatin1Char('\\')) { j += 2; continue; }
                if (body.at(j) == QLatin1Char('{')) ++depth;
                else if (body.at(j) == QLatin1Char('}')) --depth;
                ++j;
            }
            if (depth != 0) {
                out += body.mid(i);
                break;
            }
            const QString inner = body.mid(i + 2, j - i - 3);
            const int colon = inner.indexOf(QLatin1Char(':'));
            if (colon >= 0) out += expandPlaceholders(inner.mid(colon + 1));
            i = j;
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

} // namespace

QString SnippetStore::expand(const QString &lang, const QString &prefix) const {
    return expandPlaceholders(m_data.value(lang).value(prefix));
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
