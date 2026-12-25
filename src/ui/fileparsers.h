// Off-thread parsers for the shared file viewers. Every parser treats the
// input as hostile: bounded archive sizes, entry counts, XML depth and image
// pixels. Nothing here touches widgets (QImage is safe on worker threads).
#pragma once

#include <QByteArray>
#include <QColor>
#include <QHash>
#include <QImage>
#include <QJsonDocument>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QVector>

namespace lazycoder {

struct ZipEntryInfo {
  QString name;
  qint64 compressedSize = 0;
  qint64 uncompressedSize = 0;
  bool directory = false;
};

// Central-directory listing only; bounded by maxEntries. Never inflates.
QVector<ZipEntryInfo> listZip(const QString &path, int maxEntries = 5000, bool *truncated = nullptr);

struct ArchiveContents {
  QHash<QString, QByteArray> entries;
  QVector<ZipEntryInfo> listing;
  QString error;
};
// Reads and inflates entries with hard caps (total bytes, entry count, file size).
ArchiveContents readZipBounded(const QString &path, qint64 maxTotalBytes = 64 * 1024 * 1024,
                               int maxEntries = 2000);

struct WordDocument {
  QString html;
  QHash<QString, QByteArray> media; // target path (e.g. word/media/image1.png) -> bytes
  QString error;
};
WordDocument parseDocx(const QString &path);

struct SlideShape {
  QRectF rect;      // EMU coordinates relative to the slide origin
  QString text;
  bool image = false;
  QImage picture;
};
struct SlideData {
  QVector<SlideShape> shapes;
  QString notes;
};
struct PresentationData {
  QVector<SlideData> slides;
  double emuWidth = 12192000.0;
  double emuHeight = 6858000.0;
  QString error;
};
PresentationData parsePptx(const QString &path);

struct CellStyle {
  bool bold = false;
  bool italic = false;
  bool hasColor = false;
  QColor color;
  bool hasFill = false;
  QColor fill;
  QString align;
  QString numFmt;
  bool isDate = false;
};

struct SheetData {
  QString name;
  int rowCount = 0;
  int colCount = 0;
  QHash<qint64, QString> values;   // raw values / string text
  QHash<qint64, QString> formulas; // formula without leading '='
  QHash<qint64, QString> displays; // formatted display text
  QHash<qint64, int> cellStyles;   // index into styles
  QVector<CellStyle> styles;
  QVector<QString> merges;         // ranges like "A1:B2"
  QHash<int, int> colWidths;       // col -> Excel character width
  int frozenRows = 0;
  int frozenCols = 0;
  bool truncated = false;
};
struct SpreadsheetData {
  QVector<SheetData> sheets;
  QString error;
};
SpreadsheetData parseXlsx(const QString &path);
SpreadsheetData parseCsvFile(const QString &path, bool tsv);

// Bounded JSON parse (maxBytes defaults to 16 MB). Returns a null document
// with error set on failure. QJsonDocument is implicitly shared so it can be
// handed across threads safely.
QJsonDocument parseJsonBounded(const QString &path, qint64 maxBytes, QString *error);

QString excelColumnName(int col);

} // namespace lazycoder
