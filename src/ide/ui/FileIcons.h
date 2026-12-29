#pragma once
#include <QFileIconProvider>
#include <QIcon>
#include <QString>

// Material-style file icons for the explorer, chosen by file name/extension
// (VS Code file-icon-theme parity, drawn at runtime — no asset files).
// Badges: rounded language-color tile + short code ("JS", "Py", …).
// Unknown types fall back to a neutral document tile.
class FileIcons {
public:
    // Badge icon for a file name (extension or well-known basename).
    static QIcon iconForFile(const QString &fileName);
    static QIcon folderIcon(bool open = false);

private:
    FileIcons() = delete;
};

// QFileSystemModel icon source: language badges for files, material
// folders for directories.
class ViginityIconProvider : public QFileIconProvider {
public:
    ViginityIconProvider() = default;
    QIcon icon(const QFileInfo &info) const override;
    QIcon icon(IconType type) const override;
};
