#pragma once
// Universal file opening for the editor tabs and the live preview:
// classify a path by extension and build the shared FileViewer for non-code
// kinds (PDF, Office, spreadsheets, images, media, HTML/Markdown/JSON, ZIP,
// unknown binaries). Code/text kinds are handled by the code editor and
// return nullptr from makeFilePreview.

#include <QString>
#include <QStringList>

class QWidget;

namespace lazycoder {

enum class FileKind {
  Text,
  Image,
  Pdf,
  Media,
  Csv,
  Spreadsheet,
  Document,
  Html,
  Markdown,
  Json,
  Zip,
  Binary
};

FileKind classifyFile(const QString &path);
QString fileKindLabel(FileKind kind);
// True when the ContextPanel should open the file in its editable code editor
// (source editing stays available for HTML/Markdown/JSON).
bool isEditableTextKind(FileKind kind);
// Tree/list glyph name for a path (dirs: caller swaps folder/folder-open).
QString fileTypeIcon(const QString &path, bool isDir);
QString humanFileSize(qint64 bytes);

// Shared viewer widget for a path (owned by parent). Returns the FileViewer;
// for pure Text kinds callers use the code editor instead.
QWidget *makeFilePreview(const QString &path, QWidget *parent);

} // namespace lazycoder
