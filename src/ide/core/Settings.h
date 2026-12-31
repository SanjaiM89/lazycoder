#pragma once
#include <QMap>
#include <QObject>
#include <QPoint>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariant>

// Editor-workbench settings. Stored beside the desktop profile
// (<LazyCoder user data>/ide-settings.ini) so the IDE and chat share the same
// signed-in account and user-data location.
class AppSettings : public QObject {
    Q_OBJECT
public:
    explicit AppSettings(QObject *parent = nullptr, const QString &settingsFile = {});

    QString settingsFile() const { return m_settingsFile; }
    QString lastFolder() const;
    void setLastFolder(const QString &path);
    QStringList recentFolders() const;
    int editorFontSize() const;
    void setEditorFontSize(int pt);
    int editorIndentSize() const;
    void setEditorIndentSize(int spaces);
    int uiFontDelta() const;
    void setUiFontDelta(int delta);
    QString theme() const;
    void setTheme(const QString &name);
    QString filesAutoSave() const;
    void setFilesAutoSave(const QString &mode);
    int filesAutoSaveDelay() const;
    void setFilesAutoSaveDelay(int ms);
    bool filesAutoSaveWorkspaceFilesOnly() const;
    void setFilesAutoSaveWorkspaceFilesOnly(bool only);
    bool filesAutoSaveWhenNoErrors() const;
    void setFilesAutoSaveWhenNoErrors(bool only);
    QStringList workbenchOpenFiles() const;
    void setWorkbenchOpenFiles(const QStringList &files);
    QString workbenchActiveFile() const;
    void setWorkbenchActiveFile(const QString &file);
    QMap<QString, QPoint> workbenchCursors() const;
    void setWorkbenchCursors(const QMap<QString, QPoint> &cursors);
    QString sessionDir() const;
    bool isTrusted(const QString &path) const;
    void setTrusted(const QString &path, bool trusted);
    // Generic VS Code-style preference storage (settings/<id> in the IDE ini).
    QVariant setting(const QString &key, const QVariant &fallback = {}) const;
    void setSetting(const QString &key, const QVariant &value);
    void resetSetting(const QString &key);
    bool hasSetting(const QString &key) const;

private:
    QSettings makeSettings() const;
    QString m_settingsFile;
};
