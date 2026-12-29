#include "ide/ui/Icons.h"

#include "core/theme.h"
#include "ui/icons.h"

#include <QHash>

namespace {

QString mappedName(const QString &name)
{
    static const QHash<QString, QString> map = {
        {QStringLiteral("explorer"), QStringLiteral("files")},
        {QStringLiteral("files"), QStringLiteral("files")},
        {QStringLiteral("search"), QStringLiteral("search")},
        {QStringLiteral("git"), QStringLiteral("git-branch")},
        {QStringLiteral("source-control"), QStringLiteral("git-branch")},
        {QStringLiteral("problems"), QStringLiteral("circle-alert")},
        {QStringLiteral("extensions"), QStringLiteral("grid")},
        {QStringLiteral("agent"), QStringLiteral("sparkles")},
        {QStringLiteral("terminal"), QStringLiteral("terminal")},
        {QStringLiteral("settings"), QStringLiteral("settings")},
        {QStringLiteral("history"), QStringLiteral("history")},
        {QStringLiteral("timeline"), QStringLiteral("history")},
        {QStringLiteral("folder"), QStringLiteral("folder")},
        {QStringLiteral("folder-plus"), QStringLiteral("folder-plus")},
        {QStringLiteral("file"), QStringLiteral("file")},
        {QStringLiteral("file-plus"), QStringLiteral("file-plus")},
        {QStringLiteral("close"), QStringLiteral("close")},
        {QStringLiteral("plus"), QStringLiteral("plus")},
        {QStringLiteral("trash"), QStringLiteral("trash")},
        {QStringLiteral("refresh"), QStringLiteral("refresh")},
        {QStringLiteral("check"), QStringLiteral("check")},
        {QStringLiteral("split"), QStringLiteral("split")},
        {QStringLiteral("maximize"), QStringLiteral("maximize")},
        {QStringLiteral("restore"), QStringLiteral("window-restore")},
        {QStringLiteral("chevron-up"), QStringLiteral("chevron-up")},
        {QStringLiteral("chevron-down"), QStringLiteral("chevron-down")},
        {QStringLiteral("send"), QStringLiteral("send")},
        {QStringLiteral("stop"), QStringLiteral("stop")},
        {QStringLiteral("sparkles"), QStringLiteral("sparkles")},
        {QStringLiteral("checklist"), QStringLiteral("list-checks")},
        {QStringLiteral("back"), QStringLiteral("arrow-left")},
        {QStringLiteral("output"), QStringLiteral("log")},
        {QStringLiteral("debug"), QStringLiteral("bug")},
        {QStringLiteral("play"), QStringLiteral("play")},
        {QStringLiteral("account"), QStringLiteral("user")},
    };
    return map.value(name, name);
}

} // namespace

QIcon iconFor(const QString &name)
{
    const auto &theme = lazycoder::ThemeManager::instance().theme();
    static QHash<QString, QIcon> cache;
    const QString key = name + QLatin1Char('|') + theme.name;
    const auto it = cache.constFind(key);
    if (it != cache.constEnd()) return it.value();

    const QString mapped = mappedName(name);
    const QColor tint = theme.textSecondary;
    QIcon icon;
    for (int size : {16, 20, 24, 32}) {
        const QPixmap pm = lazycoder::iconPixmap(mapped, size, tint, 2.0);
        if (!pm.isNull()) icon.addPixmap(pm);
    }
    cache.insert(key, icon);
    return icon;
}
