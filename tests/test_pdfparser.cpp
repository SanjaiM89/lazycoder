// Unit tests for the built-in PDF parser and software renderer fallback.
#include "ui/pdfparser.h"

#include "filetesthelpers.h"

#include <QtTest>
#include <QImage>
#include <QTemporaryDir>

#ifdef LAZYCODER_ZIP_SUPPORT
#include <zlib.h>
#endif

using namespace lazycoder;
using namespace filetest;

namespace {

#ifdef LAZYCODER_ZIP_SUPPORT
QByteArray zlibCompress(const QByteArray &in)
{
  uLongf bound = compressBound(uLong(in.size()));
  QByteArray out(int(bound), '\0');
  const int rc = compress(reinterpret_cast<Bytef *>(out.data()), &bound,
                          reinterpret_cast<const Bytef *>(in.constData()), uLong(in.size()));
  if (rc != Z_OK) return {};
  out.resize(int(bound));
  return out;
}
#endif

QByteArray multiPagePdf(bool compressStreams)
{
  QByteArray out("%PDF-1.4\n");
  QVector<int> offsets;
  auto addObj = [&](const QByteArray &body) {
    offsets.append(out.size());
    out += QByteArray::number(offsets.size()) + " 0 obj\n" + body + "\nendobj\n";
  };
  auto makeStream = [&](const QByteArray &content) {
#ifdef LAZYCODER_ZIP_SUPPORT
    if (compressStreams) {
      const QByteArray z = zlibCompress(content);
      return "<< /Length " + QByteArray::number(z.size())
          + " /Filter /FlateDecode >>\nstream\n" + z + "\nendstream";
    }
#else
    Q_UNUSED(compressStreams)
#endif
    return "<< /Length " + QByteArray::number(content.size())
        + " >>\nstream\n" + content + "\nendstream";
  };

  addObj("<< /Type /Catalog /Pages 2 0 R >>");
  // Inherited MediaBox and Resources on /Pages node.
  addObj("<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 /MediaBox [0 0 300 200] "
         "/Resources << /Font << /F1 7 0 R >> >> >>");
  addObj("<< /Type /Page /Parent 2 0 R /Contents 5 0 R >>");
  addObj("<< /Type /Page /Parent 2 0 R /Contents 6 0 R >>");
  addObj(makeStream("0.2 0.4 0.8 rg 10 10 80 40 re f BT /F1 14 Tf 20 120 Td (Page One Alpha) Tj ET"));
  addObj(makeStream("BT /F1 14 Tf 20 120 Td [(Page ) -200 (Two ) -200 (Beta)] TJ ET"));
  addObj("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica-Bold >>");

  const int xref = out.size();
  out += "xref\n0 " + QByteArray::number(offsets.size() + 1) + "\n";
  out += "0000000000 65535 f \n";
  for (int off : offsets)
    out += QByteArray::number(off).rightJustified(10, '0') + " 0000 n \n";
  out += "trailer\n<< /Size " + QByteArray::number(offsets.size() + 1)
      + " /Root 1 0 R >>\nstartxref\n" + QByteArray::number(xref) + "\n%%EOF\n";
  return out;
}

bool imageHasNonWhitePixel(const QImage &img)
{
  for (int y = 0; y < img.height(); ++y) {
    const QRgb *line = reinterpret_cast<const QRgb *>(img.constScanLine(y));
    for (int x = 0; x < img.width(); ++x) {
      if (qRed(line[x]) < 250 || qGreen(line[x]) < 250 || qBlue(line[x]) < 250) return true;
    }
  }
  return false;
}

} // namespace

class TestPdfParser : public QObject {
  Q_OBJECT
private slots:
  void parsesMinimalPdfAndRendersPixels()
  {
    PdfDoc doc;
    QString err;
    QVERIFY2(doc.loadBytes(minimalPdf(), &err), qPrintable(err));
    QVERIFY(doc.isValid());
    QVERIFY(!doc.isEncrypted());
    QCOMPARE(doc.pageCount(), 1);
    QCOMPARE(doc.pagePointSize(0), QSizeF(200, 200));
    QVERIFY2(doc.pageText(0).contains(QStringLiteral("Hello PDF")),
             qPrintable(doc.pageText(0)));

    const QImage img = doc.renderPageScaled(0, 1.0);
    QVERIFY(!img.isNull());
    QVERIFY(img.width() > 100 && img.height() > 100);
    QVERIFY2(imageHasNonWhitePixel(img), "rendered PDF page should contain drawn text");
  }

  void parsesMultiPageWithFlateAndInheritedResources()
  {
    PdfDoc doc;
    QString err;
    QVERIFY2(doc.loadBytes(multiPagePdf(true), &err), qPrintable(err));
    QCOMPARE(doc.pageCount(), 2);
    QCOMPARE(doc.pagePointSize(0), QSizeF(300, 200));
    QCOMPARE(doc.pagePointSize(1), QSizeF(300, 200));
    QVERIFY2(doc.pageText(0).contains(QStringLiteral("Page One Alpha")),
             qPrintable(doc.pageText(0)));
    QVERIFY2(doc.pageText(1).contains(QStringLiteral("Page Two Beta")),
             qPrintable(doc.pageText(1)));

    const QImage p0 = doc.renderPage(0, QSize(300, 200));
    QVERIFY(!p0.isNull());
    QVERIFY(imageHasNonWhitePixel(p0));
    const QImage p1 = doc.renderPage(1, QSize(300, 200));
    QVERIFY(!p1.isNull());
    QVERIFY(imageHasNonWhitePixel(p1));
  }

  void rejectsCorruptAndEncryptedPdfs()
  {
    PdfDoc doc;
    QString err;
    QVERIFY(!doc.loadBytes(QByteArray("%PDF-1.4\ngarbage"), &err));
    QVERIFY(!doc.isValid());
    QVERIFY(!err.isEmpty());

    QVERIFY(!doc.loadBytes(QByteArray("not a pdf at all"), &err));
    QVERIFY(!err.isEmpty());

    QVERIFY(!doc.loadBytes(passwordPdfPlaceholder(), &err));
    QVERIFY(doc.isEncrypted());
    QVERIFY2(err.contains(QStringLiteral("password-protected"), Qt::CaseInsensitive),
             qPrintable(err));
  }

  void handlesDeeplyNestedInputSafely()
  {
    QByteArray deep("%PDF-1.4\n1 0 obj\n");
    deep += QByteArray(200, '[');
    deep += QByteArray(200, ']');
    deep += "\nendobj\n";
    PdfDoc doc;
    QString err;
    QVERIFY(!doc.loadBytes(deep, &err));
    QVERIFY(!doc.isValid());
  }

  void loadsFromDisk()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("doc.pdf"));
    QVERIFY(writeBytes(path, multiPagePdf(false)));
    PdfDoc doc;
    QString err;
    QVERIFY2(doc.load(path, &err), qPrintable(err));
    QCOMPARE(doc.pageCount(), 2);
    QVERIFY(doc.pageText(0).contains(QStringLiteral("Alpha")));
    QVERIFY(!PdfDoc::fileLooksEncrypted(path));
  }
};

QTEST_MAIN(TestPdfParser)
#include "test_pdfparser.moc"
