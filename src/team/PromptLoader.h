#pragma once
#include <QFile>
#include <QHash>
#include <QString>

namespace lazycoder {
namespace team {

inline QString loadPrompt(const QString& name, const QHash<QString, QString>& vars = {}) {
    QFile f(QStringLiteral(":/resources/prompts/") + name);
    if (!f.open(QIODevice::ReadOnly)) return QString();
    QString text = QString::fromUtf8(f.readAll());
    for (auto it = vars.constBegin(); it != vars.constEnd(); ++it) {
        text.replace(QStringLiteral("{{") + it.key() + QStringLiteral("}}"), it.value());
    }
    return text;
}

} // namespace team
} // namespace lazycoder
