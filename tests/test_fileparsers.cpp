// Part 3: hostile-input parsers for the shared file viewers. Samples are
// hand-built in-process (corrupt, oversized, deeply nested, huge-pixel).
#include "ui/fileparsers.h"

#include "filetesthelpers.h"

#include <QtTest>
#include <QColor>
#include <QDate>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QTemporaryDir>

using namespace lazycoder;
using namespace filetest;

namespace {

qint64 cellKey(int row, int col) { return (qint64(row) << 20) | qint64(col); }

} // namespace

class TestFileParsers : public QObject {
  Q_OBJECT
private slots:
  void excelColumnNames()
  {
    QCOMPARE(excelColumnName(0), QStringLiteral("A"));
    QCOMPARE(excelColumnName(25), QStringLiteral("Z"));
    QCOMPARE(excelColumnName(26), QStringLiteral("AA"));
    QCOMPARE(excelColumnName(701), QStringLiteral("ZZ"));
    QCOMPARE(excelColumnName(702), QStringLiteral("AAA"));
    QVERIFY(excelColumnName(-1).isEmpty());
  }

  void zipListingAndStoredRead()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("sample.zip"));
    QVERIFY(writeBytes(path, makeZipStored({
        {QStringLiteral("alpha.txt"), QByteArray("alpha")},
        {QStringLiteral("folder/beta.bin"), QByteArray("1234567890")},
        {QStringLiteral("empty/"), QByteArray()},
        {QStringLiteral("gamma.txt"), QByteArray("gamma")},
    })));

    const QVector<ZipEntryInfo> all = listZip(path);
    QCOMPARE(all.size(), 4);
    QCOMPARE(all.at(0).name, QStringLiteral("alpha.txt"));
    QCOMPARE(all.at(0).uncompressedSize, qint64(5));
    QCOMPARE(all.at(0).compressedSize, qint64(5));
    QVERIFY(!all.at(0).directory);
    QVERIFY(all.at(2).directory);
    QCOMPARE(all.at(2).uncompressedSize, qint64(0));

    // Entry-count cap sets the truncation flag but never inflates anything.
    bool truncated = false;
    const QVector<ZipEntryInfo> limited = listZip(path, 2, &truncated);
    QCOMPARE(limited.size(), 2);
    QVERIFY(truncated);
    truncated = false;
    QCOMPARE(listZip(path, 50, &truncated).size(), 4);
    QVERIFY(!truncated);

    const ArchiveContents contents = readZipBounded(path, 1024 * 1024, 50);
    QVERIFY2(contents.error.isEmpty(), qPrintable(contents.error));
    QCOMPARE(contents.entries.size(), 4);
    QCOMPARE(contents.entries.value(QStringLiteral("alpha.txt")), QByteArray("alpha"));
    QCOMPARE(contents.entries.value(QStringLiteral("folder/beta.bin")), QByteArray("1234567890"));
    QVERIFY(contents.entries.value(QStringLiteral("empty/")).isEmpty());
    QCOMPARE(contents.listing.size(), 4);

    // Bounded total inflation: entries that would exceed the budget are skipped.
    const ArchiveContents capped = readZipBounded(path, 8, 50);
    QVERIFY2(capped.error.isEmpty(), qPrintable(capped.error));
    QVERIFY(capped.entries.contains(QStringLiteral("alpha.txt")));
    QVERIFY(!capped.entries.contains(QStringLiteral("gamma.txt")));
    QVERIFY(!capped.entries.contains(QStringLiteral("folder/beta.bin")));

    // Entry-count cap in the reader skips the tail.
    const ArchiveContents twoOnly = readZipBounded(path, 1024 * 1024, 2);
    QCOMPARE(twoOnly.entries.size(), 2);
    QVERIFY(twoOnly.entries.contains(QStringLiteral("alpha.txt")));
    QVERIFY(!twoOnly.entries.contains(QStringLiteral("gamma.txt")));
  }

  void corruptAndMissingZip()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString bad = dir.filePath(QStringLiteral("bad.zip"));
    QVERIFY(writeText(bad, QStringLiteral("this is definitely not a zip archive at all!")));
    QVERIFY(listZip(bad).isEmpty());
    bool truncated = true;
    QVERIFY(listZip(bad, 10, &truncated).isEmpty());
    QVERIFY(!truncated);
    const ArchiveContents contents = readZipBounded(bad);
    QVERIFY(contents.entries.isEmpty());
    QVERIFY(!contents.error.isEmpty());

    const ArchiveContents missing = readZipBounded(dir.filePath(QStringLiteral("nope.zip")));
    QVERIFY(!missing.error.isEmpty());
  }

  void parsesDocx()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("sample.docx"));
    QVERIFY(writeBytes(path, makeDocx()));

    const WordDocument doc = parseDocx(path);
    QVERIFY2(doc.error.isEmpty(), qPrintable(doc.error));
    QVERIFY2(doc.html.contains(QStringLiteral("<h1>Title Text</h1>")), qPrintable(doc.html));
    QVERIFY(doc.html.contains(QStringLiteral("<b>Bold</b> plain")));
    QVERIFY(doc.html.contains(QStringLiteral("<li>Item one</li>")));
    QVERIFY(doc.html.contains(QStringLiteral("Cell A")));
    QVERIFY(doc.html.contains(QStringLiteral("Outside")));
    // Media is exposed via the internal scheme, and external links are dropped.
    QVERIFY(doc.html.contains(QStringLiteral("lazycoder-doc-media:word/media/image1.png")));
    QVERIFY(!doc.html.contains(QStringLiteral("https://example.com")));
    QVERIFY(!doc.html.contains(QStringLiteral("<a href=")));
    QVERIFY(doc.media.contains(QStringLiteral("word/media/image1.png")));
    QVERIFY(!doc.media.value(QStringLiteral("word/media/image1.png")).isEmpty());

    // Corrupt and deeply nested documents fail with a readable error.
    const QString bad = dir.filePath(QStringLiteral("bad.docx"));
    QVERIFY(writeText(bad, QStringLiteral("garbage bytes")));
    QVERIFY(!parseDocx(bad).error.isEmpty());

    const QString deep = dir.filePath(QStringLiteral("deep.docx"));
    QVERIFY(writeBytes(deep, makeDocx(true)));
    const WordDocument deepDoc = parseDocx(deep);
    QVERIFY(deepDoc.html.isEmpty());
    QVERIFY2(deepDoc.error.contains(QStringLiteral("nested too deeply")), qPrintable(deepDoc.error));
  }

  void parsesPptxAndBoundsImages()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("sample.pptx"));
    QVERIFY(writeBytes(path, makePptx()));

    const PresentationData pres = parsePptx(path);
    QVERIFY2(pres.error.isEmpty(), qPrintable(pres.error));
    QCOMPARE(pres.slides.size(), 1);
    QCOMPARE(pres.emuWidth, 9144000.0);
    QCOMPARE(pres.emuHeight, 6858000.0);
    const SlideData &slide = pres.slides.first();
    QCOMPARE(slide.notes, QStringLiteral("Speaker notes text"));
    bool sawText = false;
    bool sawImage = false;
    for (const SlideShape &shape : slide.shapes) {
      if (shape.text.contains(QStringLiteral("Hello slide"))) {
        sawText = true;
        QVERIFY(shape.text.contains(QStringLiteral("Second line")));
        QCOMPARE(shape.rect.width(), 3000000.0);
        QCOMPARE(shape.rect.x(), 100.0);
        QVERIFY(!shape.image);
      }
      if (shape.image) {
        sawImage = true;
        QVERIFY(!shape.picture.isNull());
        QVERIFY(shape.picture.width() <= 2048);
      }
    }
    QVERIFY(sawText);
    QVERIFY(sawImage);

    // A picture whose declared dimensions exceed the pixel cap is rejected.
    const QString hugePath = dir.filePath(QStringLiteral("huge-image.pptx"));
    QVERIFY(writeBytes(hugePath, makePptx(false, true)));
    const PresentationData huge = parsePptx(hugePath);
    QVERIFY2(huge.error.isEmpty(), qPrintable(huge.error));
    QCOMPARE(huge.slides.size(), 1);
    for (const SlideShape &shape : huge.slides.first().shapes) {
      QVERIFY2(!shape.image, "huge-pixel image must not be decoded");
    }

    // Deep XML is rejected.
    const QString deepPath = dir.filePath(QStringLiteral("deep.pptx"));
    QVERIFY(writeBytes(deepPath, makePptx(true, false)));
    const PresentationData deep = parsePptx(deepPath);
    QVERIFY(!deep.slides.isEmpty() || !deep.error.isEmpty());
    QVERIFY2(deep.error.contains(QStringLiteral("nested too deeply")), qPrintable(deep.error));

    const QString badPath = dir.filePath(QStringLiteral("bad.pptx"));
    QVERIFY(writeText(badPath, QStringLiteral("not a presentation")));
    QVERIFY(!parsePptx(badPath).error.isEmpty());
  }

  void parsesXlsx()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("sample.xlsx"));
    QVERIFY(writeBytes(path, makeXlsx()));

    const SpreadsheetData data = parseXlsx(path);
    QVERIFY2(data.error.isEmpty(), qPrintable(data.error));
    QCOMPARE(data.sheets.size(), 1);
    const SheetData &sheet = data.sheets.first();
    QCOMPARE(sheet.name, QStringLiteral("Data"));
    QCOMPARE(sheet.rowCount, 3);
    QCOMPARE(sheet.colCount, 3);
    QCOMPARE(sheet.values.value(cellKey(0, 0)), QStringLiteral("Hello"));
    QCOMPARE(sheet.displays.value(cellKey(0, 0)), QStringLiteral("Hello"));
    QCOMPARE(sheet.values.value(cellKey(0, 1)), QStringLiteral("2"));
    QCOMPARE(sheet.displays.value(cellKey(0, 1)), QStringLiteral("2"));
    QCOMPARE(sheet.values.value(cellKey(0, 2)), QStringLiteral("45123"));
    const QString expectedDate =
        QDate(1899, 12, 30).addDays(45123).toString(QStringLiteral("MM-dd-yy"));
    QCOMPARE(sheet.displays.value(cellKey(0, 2)), expectedDate);
    QCOMPARE(sheet.values.value(cellKey(1, 0)), QStringLiteral("5"));
    QCOMPARE(sheet.formulas.value(cellKey(1, 0)), QStringLiteral("SUM(B1:B2)"));
    QCOMPARE(sheet.values.value(cellKey(1, 1)), QStringLiteral("TRUE"));
    QCOMPARE(sheet.values.value(cellKey(2, 0)), QStringLiteral("Inline"));
    QVERIFY(sheet.merges.contains(QStringLiteral("A1:A2")));
    QCOMPARE(sheet.frozenRows, 2);
    QCOMPARE(sheet.frozenCols, 1);
    QCOMPARE(sheet.colWidths.value(0), 145);
    QCOMPARE(sheet.colWidths.value(1), 145);
    QCOMPARE(sheet.styles.size(), 2);
    const CellStyle &dateStyle = sheet.styles.at(1);
    QVERIFY(dateStyle.bold);
    QVERIFY(dateStyle.hasFill);
    QCOMPARE(dateStyle.fill, QColor(QStringLiteral("#00ff00")));
    QVERIFY(dateStyle.hasColor);
    QCOMPARE(dateStyle.color, QColor(QStringLiteral("#ff0000")));
    QCOMPARE(dateStyle.align, QStringLiteral("center"));
    QVERIFY(dateStyle.isDate);
    QCOMPARE(sheet.cellStyles.value(cellKey(0, 2)), 1);
    QVERIFY(!sheet.truncated);

    const QString bad = dir.filePath(QStringLiteral("bad.xlsx"));
    QVERIFY(writeText(bad, QStringLiteral("garbage")));
    QVERIFY(!parseXlsx(bad).error.isEmpty());

    const QString deep = dir.filePath(QStringLiteral("deep.xlsx"));
    QVERIFY(writeBytes(deep, makeXlsx(true)));
    const SpreadsheetData deepData = parseXlsx(deep);
    QVERIFY(deepData.sheets.isEmpty());
    QVERIFY2(deepData.error.contains(QStringLiteral("nested too deeply")),
             qPrintable(deepData.error));
  }

  void parsesCsvAndTsv()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString csv = dir.filePath(QStringLiteral("people.csv"));
    QVERIFY(writeBytes(csv, makeCsv()));
    const SpreadsheetData data = parseCsvFile(csv, false);
    QVERIFY2(data.error.isEmpty(), qPrintable(data.error));
    QCOMPARE(data.sheets.size(), 1);
    const SheetData &sheet = data.sheets.first();
    QCOMPARE(sheet.name, QStringLiteral("people"));
    QCOMPARE(sheet.rowCount, 2);
    QCOMPARE(sheet.colCount, 3);
    QCOMPARE(sheet.displays.value(cellKey(0, 0)), QStringLiteral("name"));
    QCOMPARE(sheet.displays.value(cellKey(1, 0)), QStringLiteral("Ada, Lovelace"));
    QCOMPARE(sheet.displays.value(cellKey(1, 1)), QStringLiteral("line1\nline2"));
    QCOMPARE(sheet.displays.value(cellKey(1, 2)), QStringLiteral("10"));
    QVERIFY(!sheet.truncated);

    const QString tsv = dir.filePath(QStringLiteral("table.tsv"));
    QVERIFY(writeText(tsv, QStringLiteral("a\tb\n1\t2\n")));
    const SpreadsheetData tsvData = parseCsvFile(tsv, true);
    QVERIFY2(tsvData.error.isEmpty(), qPrintable(tsvData.error));
    QCOMPARE(tsvData.sheets.first().rowCount, 2);
    QCOMPARE(tsvData.sheets.first().colCount, 2);
    QCOMPARE(tsvData.sheets.first().displays.value(cellKey(0, 0)), QStringLiteral("a"));
    QCOMPARE(tsvData.sheets.first().displays.value(cellKey(1, 1)), QStringLiteral("2"));

    // Column cap: extra columns are dropped and flagged as truncated.
    QStringList columns;
    for (int i = 0; i < 1030; ++i) columns << QStringLiteral("c%1").arg(i);
    const QString wide = dir.filePath(QStringLiteral("wide.csv"));
    QVERIFY(writeText(wide, columns.join(QLatin1Char(',')) + QLatin1Char('\n')));
    const SpreadsheetData wideData = parseCsvFile(wide, false);
    QCOMPARE(wideData.sheets.first().colCount, 1024);
    QVERIFY(wideData.sheets.first().truncated);

    QVERIFY(!parseCsvFile(dir.filePath(QStringLiteral("missing.csv")), false).error.isEmpty());
  }

  void parsesJsonBounded()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString good = dir.filePath(QStringLiteral("config.json"));
    QVERIFY(writeText(good, QStringLiteral("{\"name\":\"lazy\",\"count\":3,\"ok\":true}")));
    QString error = QStringLiteral("unset");
    const QJsonDocument doc = parseJsonBounded(good, 4096, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QVERIFY(doc.isObject());
    QCOMPARE(doc.object().value(QStringLiteral("name")).toString(), QStringLiteral("lazy"));
    QCOMPARE(doc.object().value(QStringLiteral("count")).toInt(), 3);
    QVERIFY(doc.object().value(QStringLiteral("ok")).toBool());

    // Invalid JSON is rejected with a parse error.
    const QString bad = dir.filePath(QStringLiteral("bad.json"));
    QVERIFY(writeText(bad, QStringLiteral("{bad")));
    const QJsonDocument badDoc = parseJsonBounded(bad, 4096, &error);
    QVERIFY(badDoc.isNull());
    QVERIFY2(error.contains(QStringLiteral("Invalid JSON")), qPrintable(error));

    // Oversized input is rejected before parsing.
    const QJsonDocument huge = parseJsonBounded(good, 8, &error);
    QVERIFY(huge.isNull());
    QVERIFY2(error.contains(QStringLiteral("too large")), qPrintable(error));

    QVERIFY(parseJsonBounded(dir.filePath(QStringLiteral("missing.json")), 4096, &error).isNull());
    QVERIFY(error.contains(QStringLiteral("Could not open")));
  }
};

QTEST_MAIN(TestFileParsers)
#include "test_fileparsers.moc"
