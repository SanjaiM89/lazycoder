#include "ide/core/Settings.h"
#include "ide/ui/ThemeRegistry.h"

#include "core/paths.h"

#include <QDir>
#include <QStandardPaths>

AppSettings::AppSettings(QObject *parent, const QString &settingsFile)
    : QObject(parent), m_settingsFile(settingsFile) {}

QSettings AppSettings::makeSettings() const {
    if (!m_settingsFile.isEmpty()) return QSettings(m_settingsFile, QSettings::IniFormat);
    return QSettings(lazycoder::paths::userDataDir() + QStringLiteral("/ide-settings.ini"),
                     QSettings::IniFormat);
}

QString AppSettings::lastFolder() const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("lastFolder")).toString();
}

void AppSettings::setLastFolder(const QString &path) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("lastFolder"), path);
    QStringList recent = s.value(QStringLiteral("recentFolders")).toStringList();
    recent.removeAll(path);
    recent.prepend(path);
    while (recent.size() > 8) recent.removeLast();
    s.setValue(QStringLiteral("recentFolders"), recent);
}

QStringList AppSettings::recentFolders() const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("recentFolders")).toStringList();
}

int AppSettings::editorFontSize() const {
    QSettings s = makeSettings();
    return qBound(8, s.value(QStringLiteral("editor/fontSize"), 11).toInt(), 28);
}

void AppSettings::setEditorFontSize(int pt) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("editor/fontSize"), qBound(8, pt, 28));
}

int AppSettings::editorIndentSize() const {
    QSettings s = makeSettings();
    return qBound(1, s.value(QStringLiteral("editor/indentSize"), 4).toInt(), 8);
}

void AppSettings::setEditorIndentSize(int spaces) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("editor/indentSize"), qBound(1, spaces, 8));
}

int AppSettings::uiFontDelta() const {
    QSettings s = makeSettings();
    return qBound(-3, s.value(QStringLiteral("ui/fontDelta"), 0).toInt(), 8);
}

void AppSettings::setUiFontDelta(int delta) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("ui/fontDelta"), qBound(-3, delta, 8));
}

QString AppSettings::theme() const {
    QSettings s = makeSettings();
    const QString t = s.value(QStringLiteral("ui/theme"), ThemeRegistry::defaultId()).toString();
    return ThemeRegistry::instance().contains(t) ? t : ThemeRegistry::defaultId();
}

void AppSettings::setTheme(const QString &name) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("ui/theme"), name);
}

QString AppSettings::filesAutoSave() const {
    QSettings s = makeSettings();
    const QString mode = s.value(QStringLiteral("files/autoSave"), QStringLiteral("off")).toString();
    if (mode == QStringLiteral("afterDelay") || mode == QStringLiteral("onFocusChange")
        || mode == QStringLiteral("onWindowChange"))
        return mode;
    return QStringLiteral("off");
}

void AppSettings::setFilesAutoSave(const QString &mode) {
    QSettings s = makeSettings();
    if (mode == QStringLiteral("afterDelay") || mode == QStringLiteral("onFocusChange")
        || mode == QStringLiteral("onWindowChange"))
        s.setValue(QStringLiteral("files/autoSave"), mode);
    else
        s.setValue(QStringLiteral("files/autoSave"), QStringLiteral("off"));
}

int AppSettings::filesAutoSaveDelay() const {
    QSettings s = makeSettings();
    return qBound(100, s.value(QStringLiteral("files/autoSaveDelay"), 1000).toInt(), 10000);
}

void AppSettings::setFilesAutoSaveDelay(int ms) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("files/autoSaveDelay"), qBound(100, ms, 10000));
}

bool AppSettings::filesAutoSaveWorkspaceFilesOnly() const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("files/autoSaveWorkspaceFilesOnly"), false).toBool();
}

void AppSettings::setFilesAutoSaveWorkspaceFilesOnly(bool only) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("files/autoSaveWorkspaceFilesOnly"), only);
}

bool AppSettings::filesAutoSaveWhenNoErrors() const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("files/autoSaveWhenNoErrors"), false).toBool();
}

void AppSettings::setFilesAutoSaveWhenNoErrors(bool only) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("files/autoSaveWhenNoErrors"), only);
}

QStringList AppSettings::workbenchOpenFiles() const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("workbench/openFiles")).toStringList();
}

void AppSettings::setWorkbenchOpenFiles(const QStringList &files) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("workbench/openFiles"), files);
}

QString AppSettings::workbenchActiveFile() const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("workbench/activeFile")).toString();
}

void AppSettings::setWorkbenchActiveFile(const QString &file) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("workbench/activeFile"), file);
}

QMap<QString, QPoint> AppSettings::workbenchCursors() const {
    QMap<QString, QPoint> out;
    QSettings s = makeSettings();
    const int n = s.beginReadArray(QStringLiteral("workbench/cursors"));
    for (int i = 0; i < n; ++i) {
        s.setArrayIndex(i);
        const QString file = s.value(QStringLiteral("file")).toString();
        if (file.isEmpty()) continue;
        out.insert(file, QPoint(qMax(1, s.value(QStringLiteral("column"), 1).toInt()),
                                qMax(1, s.value(QStringLiteral("line"), 1).toInt())));
    }
    s.endArray();
    return out;
}

void AppSettings::setWorkbenchCursors(const QMap<QString, QPoint> &cursors) {
    QSettings s = makeSettings();
    s.beginWriteArray(QStringLiteral("workbench/cursors"), cursors.size());
    int i = 0;
    for (auto it = cursors.constBegin(); it != cursors.constEnd(); ++it, ++i) {
        s.setArrayIndex(i);
        s.setValue(QStringLiteral("file"), it.key());
        s.setValue(QStringLiteral("line"), qMax(1, it.value().y()));
        s.setValue(QStringLiteral("column"), qMax(1, it.value().x()));
    }
    s.endArray();
}

QString AppSettings::sessionDir() const {
    const QString dir = lazycoder::paths::userDataDir() + QStringLiteral("/ide-sessions");
    QDir().mkpath(dir);
    return dir;
}

bool AppSettings::isTrusted(const QString &path) const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("trust/") + path, false).toBool();
}

void AppSettings::setTrusted(const QString &path, bool trusted) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("trust/") + path, trusted);
}

QVariant AppSettings::setting(const QString &key, const QVariant &fallback) const {
    QSettings s = makeSettings();
    return s.value(QStringLiteral("settings/") + key, fallback);
}

void AppSettings::setSetting(const QString &key, const QVariant &value) {
    QSettings s = makeSettings();
    s.setValue(QStringLiteral("settings/") + key, value);
}

void AppSettings::resetSetting(const QString &key) {
    QSettings s = makeSettings();
    s.remove(QStringLiteral("settings/") + key);
}

bool AppSettings::hasSetting(const QString &key) const {
    QSettings s = makeSettings();
    return s.contains(QStringLiteral("settings/") + key);
}
