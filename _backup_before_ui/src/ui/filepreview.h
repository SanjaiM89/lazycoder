#pragma once
// Universal file opening for the editor tabs and the live preview:
// classify a path by extension and build a preview widget for non-text
// kinds (image, PDF, audio/video, CSV/spreadsheets, Office documents).
// Text kinds are handled by the code editor and return nullptr here.

#include <QString>
#include <QStringList>

class QWidget;

namespace lazycoder {

enum class FileKind { Text, Image, Pdf, Media, Csv, Spreadsheet, Document, Binary };

FileKind classifyFile(const QString &path);
QString fileKindLabel(FileKind kind);
// Tree/list glyph name for a path (dirs: caller swaps folder/folder-open).
QString fileTypeIcon(const QString &path, bool isDir);
QString humanFileSize(qint64 bytes);

// Preview widget for non-Text kinds (owned by parent). nullptr for Text.
QWidget *makeFilePreview(const QString &path, QWidget *parent);

} // namespace lazycoder
